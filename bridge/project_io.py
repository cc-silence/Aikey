# -*- coding: utf-8 -*-
"""工程文件保存/打开（saveProject / loadProject 桥方法）。

工程格式是 JSON（扩展名 .mattebox.json，自动保存加 .autosave 后缀），
结构由 C++ 图模型 toJson 产出（docs/NODE_DESIGN.md 写死格式）：
  {"format": "mattebox-project", "version": 1,
   "graph": {"nodes": [...], "connections": [...], "frames": [...],
             "settings": {...}},
   "timeline": {...}, "viewer": {...}}
桥只做三件事：校验结构（中文报错，说清哪错）、原子写盘（临时文件+
改名，写一半断电不毁原工程）、打开时检查节点结果文件还在不在
（不在的进 warnings 并把该节点状态标回 dirty，不假装结果还在）。
图本身的语义校验（成环、端口兼容）在 C++ 图模型里，桥不重复一份。
"""
from __future__ import annotations

import json
import os
import tempfile

from common import BridgeError, _check_str

PROJECT_FORMAT = "mattebox-project"
PROJECT_VERSION = 1
# 与 C++ node_types.h 注册表一致；加新节点类型时两边一起加
# （设计文档「扩展新节点」清单里写了这一步）。
KNOWN_NODE_TYPES = {
    "loader", "select", "matte", "refine", "export",
    "colorCorrector", "ocioColorSpace", "gamut", "colorSpace", "merge",
}
NODE_STATES = {"idle", "dirty", "running", "done", "failed", "paused"}


def _fail(message):
    raise BridgeError("PROJECT_INVALID", message)


def validate_project(project):
    """结构校验。返回归一化后的 project（补默认值），错了抛中文错。"""
    if not isinstance(project, dict):
        _fail("工程内容必须是一个 JSON 对象，收到的是：%s"
              % type(project).__name__)
    if project.get("format") != PROJECT_FORMAT:
        _fail("这不是 MatteBox 工程文件（format 是 %r，应该是 %r）。"
              "检查是不是选错了文件。" % (project.get("format"), PROJECT_FORMAT))
    version = project.get("version")
    if not isinstance(version, int) or isinstance(version, bool):
        _fail("工程文件缺少版本号（version），文件可能损坏或不是工程文件。")
    if version > PROJECT_VERSION:
        _fail("工程文件是新版本（v%d）存的，这个 MatteBox 只认到 v%d。"
              "升级 MatteBox 再打开，别用旧版硬开。" % (version, PROJECT_VERSION))
    graph = project.get("graph")
    if not isinstance(graph, dict):
        _fail("工程文件里没有 graph（节点图），文件可能损坏。")
    nodes = graph.get("nodes")
    if not isinstance(nodes, list):
        _fail("工程文件的 graph.nodes 必须是列表。")
    node_ids = set()
    for index, node in enumerate(nodes):
        if not isinstance(node, dict):
            _fail("第 %d 个节点不是对象，工程文件损坏。" % (index + 1))
        node_id = node.get("id")
        if not isinstance(node_id, str) or not node_id:
            _fail("第 %d 个节点没有 id，工程文件损坏。" % (index + 1))
        if node_id in node_ids:
            _fail("节点 id 重复：%s。工程文件损坏（两个节点同名），"
                  "没法打开。" % node_id)
        node_ids.add(node_id)
        node_type = node.get("type")
        if node_type not in KNOWN_NODE_TYPES:
            _fail("节点「%s」的类型不认识：%r。这个工程可能是新版本"
                  "MatteBox 存的（有新节点类型），升级后再打开。"
                  % (node.get("name") or node_id, node_type))
        if node.get("params") is not None \
                and not isinstance(node["params"], dict):
            _fail("节点「%s」的参数（params）必须是对象。"
                  % (node.get("name") or node_id))
        state = node.get("state", "idle")
        if state not in NODE_STATES:
            _fail("节点「%s」的状态不认识：%r。"
                  % (node.get("name") or node_id, state))
    connections = graph.get("connections") or []
    if not isinstance(connections, list):
        _fail("工程文件的 graph.connections 必须是列表。")
    for index, conn in enumerate(connections):
        if not isinstance(conn, dict):
            _fail("第 %d 条连线不是对象，工程文件损坏。" % (index + 1))
        for side in ("from_node", "to_node"):
            if conn.get(side) not in node_ids:
                _fail("第 %d 条连线连到了不存在的节点：%r。"
                      "工程文件损坏。" % (index + 1, conn.get(side)))
        for side in ("from_port", "to_port"):
            if not isinstance(conn.get(side), str) or not conn.get(side):
                _fail("第 %d 条连线缺 %s，工程文件损坏。" % (index + 1, side))
        waypoints = conn.get("waypoints") or []
        if not isinstance(waypoints, list) or not all(
                isinstance(w, dict)
                and isinstance(w.get("x"), (int, float))
                and isinstance(w.get("y"), (int, float))
                for w in waypoints):
            _fail("第 %d 条连线的折点（waypoints）格式不对。" % (index + 1))
    frames = graph.get("frames") or []
    if not isinstance(frames, list):
        _fail("工程文件的 graph.frames（框）必须是列表。")
    for frame in frames:
        if not isinstance(frame, dict):
            _fail("工程文件里有一个框不是对象，文件损坏。")
        for member in frame.get("node_ids") or []:
            if member not in node_ids:
                _fail("框「%s」里有不存在的节点：%r。"
                      % (frame.get("name") or frame.get("id"), member))
    return project


def _result_warnings(project):
    """打开时查节点结果还在不在：done 节点的 outputs 路径没了就
    标回 dirty 并警告，不让界面拿着空槽当有结果。"""
    warnings = []
    for node in project["graph"]["nodes"]:
        if node.get("state") != "done":
            continue
        outputs = node.get("outputs") or {}
        missing = []
        for route, entry in outputs.items():
            if not isinstance(entry, dict):
                continue
            files = entry.get("files") or []
            if files and not os.path.isfile(files[0]):
                missing.append(route)
        if missing:
            node["state"] = "dirty"
            warnings.append(
                "节点「%s」的结果文件不在了（%s），已标为需要重跑。"
                % (node.get("name") or node["id"], "、".join(missing)))
    return warnings


def do_save_project(params):
    path = params.get("path", "")
    _check_str(path, "工程文件路径")
    if not path:
        raise BridgeError("PARAM_INVALID",
                          "没给工程文件路径（path），不知道存哪。")
    project = validate_project(params.get("project"))
    directory = os.path.dirname(os.path.abspath(path))
    os.makedirs(directory, exist_ok=True)
    text = json.dumps(project, ensure_ascii=False, indent=2)
    # 原子写：先写同目录临时文件，fsync 后改名覆盖。写一半断电/
    # 被杀，原工程还在。
    fd, tmp = tempfile.mkstemp(dir=directory, prefix=".mattebox-",
                               suffix=".tmp")
    try:
        with os.fdopen(fd, "w", encoding="utf-8") as handle:
            handle.write(text)
            handle.flush()
            os.fsync(handle.fileno())
        os.replace(tmp, path)
    except OSError as e:
        try:
            os.remove(tmp)
        except OSError:
            pass
        raise BridgeError("PROJECT_SAVE_FAILED",
                          "工程没存上：%s\n%s\n检查目录能不能写、"
                          "磁盘满没满。" % (path, e))
    return {"path": path, "bytes": len(text.encode("utf-8")),
            "node_count": len(project["graph"]["nodes"])}


def do_load_project(params):
    path = params.get("path", "")
    _check_str(path, "工程文件路径")
    if not path:
        raise BridgeError("PARAM_INVALID", "没给工程文件路径（path）。")
    if not os.path.isfile(path):
        raise BridgeError("FILE_NOT_FOUND",
                          "工程文件找不到：%s\n检查路径，或者它被"
                          "移动/改名了。" % path)
    try:
        with open(path, "r", encoding="utf-8") as handle:
            project = json.load(handle)
    except ValueError as e:
        raise BridgeError("PROJECT_INVALID",
                          "工程文件不是合法 JSON，读不出来：%s\n%s\n"
                          "文件可能损坏；同目录下有 .autosave 自动"
                          "保存的话，可以试着打开那个。" % (path, e))
    except OSError as e:
        raise BridgeError("PROJECT_LOAD_FAILED",
                          "工程文件读不出来：%s\n%s" % (path, e))
    project = validate_project(project)
    warnings = _result_warnings(project)
    return {"path": path, "project": project, "warnings": warnings,
            "node_count": len(project["graph"]["nodes"])}

#include "child_window_host.h"
#include "application_window_policy.h"
#include "../controls/app_dialog.h"
#include "../controls/file_viewport_fade.h"
#include "../../windowing/frameless_window.h"
#include "../../windowing/title_bar.h"
#include "../../runtime/performance_policy.h"
#include <QScrollArea>
#include <QCloseEvent>
#include <QWindow>
#include <QLayout>
#include <QVBoxLayout>
#include "../theme/theme.h"
#include <QVariant>

ChildWindowHost::ChildWindowHost(QWidget *owner):QObject(owner),m_owner(owner){
    setObjectName("sharedChildWindowHost");owner->installEventFilter(this);
}
ChildWindowHost *ChildWindowHost::forOwner(QWidget *owner){
    if(!owner)return nullptr;
    owner=owner->window();
    if(auto *host=qobject_cast<ChildWindowHost *>(owner->property("independentWindowHost").value<QObject *>()))
        return host;
    if(auto *existing=owner->findChild<ChildWindowHost *>("sharedChildWindowHost",Qt::FindDirectChildrenOnly))return existing;
    return new ChildWindowHost(owner);
}
ChildWindowHost::~ChildWindowHost(){
    const auto remaining=m_all;m_all.clear();for(auto *window:remaining)delete window;
}
QWidget *ChildWindowHost::ownerWindow() const{return m_owner.data();}
FramelessWindow *ChildWindowHost::find(const QString &key)const{return m_windows.value(key).data();}
FramelessWindow *ChildWindowHost::open(const QString &key,const QString &title,std::function<QWidget *()> createLayout,QSize preferred,QSize minimum,bool restoreAtLeastPreferred,bool *created,const QString &geometryKey,std::function<QWidget *()> createFooter){
    if(created)*created=false;
    if(!m_owner||key.isEmpty()||!createLayout)return nullptr;
    auto *window=m_windows.value(key).data();
    if(window&&window->isVisible()){
        AppDialog::retireForChildWindow(m_owner);
        ApplicationWindowPolicy::reveal(window);return window;
    }
    auto *content=createLayout();if(!content)return nullptr;
    // The host owns the lifecycle, but independent top-level windows must not
    // join their owner's activation or native stacking group.
    window=new FramelessWindow;window->setObjectName("independentChildWindow");
    window->setProperty("independentWindowHost",QVariant::fromValue(static_cast<QObject *>(this)));
    window->setProperty("childWindowKey",key);window->setAttribute(Qt::WA_DeleteOnClose);
    window->setWindowTitle(title);
    if(window->windowHandle())window->windowHandle()->setScreen(m_owner->screen());
    window->setMinimumSize(minimum+QSize(2*window->shadowInset(),2*window->shadowInset()));window->setInitialSize(preferred);
    auto *scroll=new QScrollArea;scroll->setFrameShape(QFrame::NoFrame);scroll->setWidgetResizable(true);
    scroll->setWidget(content);content->setAutoFillBackground(false);scroll->viewport()->setAutoFillBackground(false);
    if(auto *footer=createFooter?createFooter():nullptr){
        footer->setObjectName("independentWindowFooter");
        auto *body=new QWidget;
        auto *layout=new QVBoxLayout(body);
        layout->setContentsMargins(0,0,0,0);
        layout->setSpacing(0);
        layout->addWidget(scroll,1);
        layout->addWidget(footer);
        const auto applyMargins=[footer]{footer->setContentsMargins(Theme::pageMargins());};
        connect(Theme::notifier(),&Theme::Notifier::scaleChanged,footer,applyMargins);
        applyMargins();
        window->setContent(body);
        layout->activate();
    }else window->setContent(scroll);
    window->titleBar()->hideLeadingAuxiliaryContent();
    // Finish synchronous style/layout preparation while the native host is hidden.
    // Never pump events here: that can expose a half-constructed window.
    window->ensurePolished();content->ensurePolished();
    if(content->layout())content->layout()->activate();
    window->layout()->activate();
    window->setStateKey("child/"+(geometryKey.isEmpty()?key:geometryKey),restoreAtLeastPreferred?window->size():QSize());PerformancePolicy::instance()->attachWindow(window);
    m_windows.insert(key,window);m_all.insert(window);
    connect(window,&QObject::destroyed,this,[this,key,window]{
        m_all.remove(window);
        const auto current=m_windows.value(key);
        // QPointer is already cleared when destroyed is delivered. A newer
        // same-key window must survive retirement of the old deferred close.
        if(!current||current==window)m_windows.remove(key);
    });
    AppDialog::retireForChildWindow(m_owner);window->showSavedState();
    PerformancePolicy::instance()->afterFrame(window,"child-window-settled");
    window->raise();window->activateWindow();if(created)*created=true;return window;
}
bool ChildWindowHost::eventFilter(QObject *object,QEvent *event){
    if(object==m_owner&&event->type()==QEvent::Close&&!m_owner->property("applicationCloseManaged").toBool()){
        if(!closeChildren()){static_cast<QCloseEvent *>(event)->ignore();return true;}
    }
    return QObject::eventFilter(object,event);
}
bool ChildWindowHost::closeChildren(){
    const auto windows=m_windows;
    for(const auto &window:windows)if(window&&!window->close())return false;
    return true;
}

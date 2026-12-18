/****************************************************************************
** QOS2SystemTrayIcon - QPlatformSystemTrayIcon for OS/2 via xsystray.
**
** Talks to the "Extended System Tray" XCenter widget through its public
** xsystray.dll API. The widget must be installed and active on the desktop;
** otherwise isSystemTrayAvailable() returns false and Qt shows no icon.
****************************************************************************/

#ifndef QOS2SYSTEMTRAYICON_H
#define QOS2SYSTEMTRAYICON_H

#include <qpa/qplatformsystemtrayicon.h>

#include <QtCore/QLibrary>
#include <QtCore/QRect>
#include <QtGui/QIcon>

#include <QtCore/qt_os2.h>

QT_BEGIN_NAMESPACE

void os2TrayLog(const QString &message);

class QOS2SystemTrayIcon : public QPlatformSystemTrayIcon
{
public:
    QOS2SystemTrayIcon();
    ~QOS2SystemTrayIcon() override;

    void init() override;
    void cleanup() override;
    void updateIcon(const QIcon &icon) override;
    void updateToolTip(const QString &tooltip) override;
    void updateMenu(QPlatformMenu *menu) override;
    QRect geometry() const override;
    void showMessage(const QString &title, const QString &msg,
                     const QIcon &icon, MessageIcon iconType, int msecs) override;
    bool isSystemTrayAvailable() const override;
    bool supportsMessages() const override;

    void processNotify(ULONG notifyCode, void *data);
    void processCreated();

private:
    void addToTray();
    void removeFromTray();
    void handleNotify(ULONG notifyCode, void *data);
    void reAddIcons();

    HWND m_hwnd = NULLHANDLE;
    HPOINTER m_icon = NULLHANDLE;
    QIcon m_qicon;
    QString m_toolTip;
    QPlatformMenu *m_menu = nullptr;
    bool m_added = false;
};

QT_END_NAMESPACE

#endif // QOS2SYSTEMTRAYICON_H

/****************************************************************************
** QOS2SystemTrayIcon - OS/2 system tray support through xsystray.dll.
****************************************************************************/

#include "qos2systemtrayicon.h"

#include "qos2context.h"
#include "qos2screen.h"

#include <QtGui/QGuiApplication>
#include <QtGui/QIcon>
#include <QtGui/QImage>
#include <QtGui/QPainter>
#include <QtGui/QPixmap>
#include <QtGui/QScreen>
#include <QtCore/QDebug>

QT_BEGIN_NAMESPACE

namespace {

constexpr ULONG WM_XST_MYNOTIFY = WM_USER + 1000;

inline PCSZ asPcsz(const char *text) { return reinterpret_cast<PCSZ>(text); }

// xsystray notification codes (XST_IN_* from the public xsystray.h API)
enum { XST_IN_MOUSE = 1, XST_IN_CONTEXT = 2, XST_IN_WHEEL = 3 };

struct XSTMOUSEMSG { ULONG ulMouseMsg; POINTS ptsPointerPos; USHORT fsHitTestRes; USHORT fsFlags; };
struct XSTCONTEXTMSG { POINTS ptsPointerPos; USHORT fPointer; };

typedef BOOL (EXPENTRY *XstQueryVersion)(PULONG, PULONG, PULONG);
typedef BOOL (EXPENTRY *XstAddIcon)(HWND, USHORT, HPOINTER, PCSZ, ULONG, ULONG);
typedef BOOL (EXPENTRY *XstReplaceIcon)(HWND, USHORT, HPOINTER);
typedef BOOL (EXPENTRY *XstRemoveIcon)(HWND, USHORT);
typedef BOOL (EXPENTRY *XstSetToolTip)(HWND, USHORT, PCSZ);
typedef BOOL (EXPENTRY *XstQueryRect)(HWND, USHORT, PRECTL);
typedef ULONG (EXPENTRY *XstCreatedMsgId)();
typedef ULONG (EXPENTRY *XstMaxTextLen)();

XstQueryVersion xstQueryVersion = nullptr;
XstAddIcon xstAddIcon = nullptr;
XstReplaceIcon xstReplaceIcon = nullptr;
XstRemoveIcon xstRemoveIcon = nullptr;
XstSetToolTip xstSetToolTip = nullptr;
XstQueryRect xstQueryRect = nullptr;
XstCreatedMsgId xstCreatedMsgId = nullptr;
XstMaxTextLen xstMaxTextLen = nullptr;

ULONG wmXstCreated = 0;

bool resolveXsystray()
{
    static bool tried = false;
    static bool resolved = false;
    if (tried)
        return resolved;
    tried = true;

    static QLibrary lib(QStringLiteral("xsystray"));
    lib.setLoadHints(QLibrary::ResolveAllSymbolsHint);
    if (!lib.load())
        return false;
    QLibrary *libPtr = &lib;
    auto resolve = [libPtr](void *&ptr, const char *name) {
        ptr = reinterpret_cast<void *>(libPtr->resolve(name));
        return ptr != nullptr;
    };
    if (!resolve(reinterpret_cast<void *&>(xstQueryVersion), "xstQuerySysTrayVersion") ||
        !resolve(reinterpret_cast<void *&>(xstAddIcon), "xstAddSysTrayIcon") ||
        !resolve(reinterpret_cast<void *&>(xstReplaceIcon), "xstReplaceSysTrayIcon") ||
        !resolve(reinterpret_cast<void *&>(xstRemoveIcon), "xstRemoveSysTrayIcon") ||
        !resolve(reinterpret_cast<void *&>(xstSetToolTip), "xstSetSysTrayIconToolTip") ||
        !resolve(reinterpret_cast<void *&>(xstQueryRect), "xstQuerySysTrayIconRect") ||
        !resolve(reinterpret_cast<void *&>(xstCreatedMsgId), "xstGetSysTrayCreatedMsgId") ||
        !resolve(reinterpret_cast<void *&>(xstMaxTextLen), "xstGetSysTrayMaxTextLen")) {
        qCWarning(lcQpaWindows, "QSystemTrayIcon: xsystray.dll not found or incomplete");
        return false;
    }
    wmXstCreated = xstCreatedMsgId();
    resolved = true;
    return true;
}

// Convert a QIcon into an OS/2 HPOINTER. The XCenter widget makes a private
// copy of the pointer when the icon is added, so we may destroy ours afterwards.
HPOINTER iconToPointer(const QIcon &icon)
{
    if (icon.isNull())
        return NULLHANDLE;

    const int width = WinQuerySysValue(HWND_DESKTOP, SV_CXICON);
    const int height = WinQuerySysValue(HWND_DESKTOP, SV_CYICON);
    QPixmap pixmap = icon.pixmap(icon.actualSize(QSize(width, height)));
    if (pixmap.isNull())
        return NULLHANDLE;

    if (pixmap.width() < width || pixmap.height() < height) {
        QPixmap centered(width, height);
        centered.fill(Qt::transparent);
        QPainter painter(&centered);
        painter.drawPixmap((width - pixmap.width()) / 2,
                           (height - pixmap.height()) / 2, pixmap);
        pixmap = centered;
    }

    QImage image = pixmap.toImage().convertToFormat(QImage::Format_ARGB32).mirrored();

    char bmi[sizeof(BITMAPINFOHEADER2) + 16];
    memset(bmi, 0, sizeof(bmi));
    BITMAPINFOHEADER2 *header = reinterpret_cast<BITMAPINFOHEADER2 *>(bmi);
    header->cbFix = sizeof(BITMAPINFOHEADER2);
    header->cx = width;
    header->cy = height;
    header->cPlanes = 1;
    header->cBitCount = 32;

    HPS hps = WinGetScreenPS(HWND_DESKTOP);
    HBITMAP color = GpiCreateBitmap(hps, header, CBM_INIT,
                                    reinterpret_cast<PBYTE>(image.bits()),
                                    reinterpret_cast<PBITMAPINFO2>(bmi));
    if (!color) {
        WinReleasePS(hps);
        return NULLHANDLE;
    }

    // 1-bpp AND/XOR mask required by WinCreatePointerIndirect().
    QImage mask = image.createAlphaMask().convertToFormat(QImage::Format_Mono);
    mask.invertPixels();
    QImage combined(width, height * 2, QImage::Format_Mono);
    combined.fill(Qt::color0);
    for (int y = 0; y < qMin(height, mask.height()); ++y) {
        const uchar *src = mask.constScanLine(y);
        memcpy(combined.scanLine(y), src, qMin(mask.bytesPerLine(), combined.bytesPerLine()));
    }
    memset(header, 0, sizeof(BITMAPINFOHEADER2));
    header->cbFix = sizeof(BITMAPINFOHEADER2);
    header->cx = width;
    header->cy = height * 2;
    header->cPlanes = 1;
    header->cBitCount = 1;
    header->cclrUsed = 2;
    PULONG palette = reinterpret_cast<PULONG>(bmi + sizeof(BITMAPINFOHEADER2));
    palette[0] = 0;
    palette[1] = 0x00FFFFFF;
    HBITMAP andMask = GpiCreateBitmap(hps, header, CBM_INIT,
                                      reinterpret_cast<PBYTE>(combined.bits()),
                                      reinterpret_cast<PBITMAPINFO2>(bmi));

    POINTERINFO info;
    memset(&info, 0, sizeof(info));
    info.fPointer = TRUE;
    info.hbmColor = color;
    info.hbmPointer = andMask;
    HPOINTER pointer = WinCreatePointerIndirect(HWND_DESKTOP, &info);

    GpiDeleteBitmap(color);
    if (andMask)
        GpiDeleteBitmap(andMask);
    WinReleasePS(hps);
    return pointer;
}

MRESULT EXPENTRY trayWindowProc(HWND hwnd, ULONG msg, MPARAM mp1, MPARAM mp2)
{
    auto *self = reinterpret_cast<QOS2SystemTrayIcon *>(WinQueryWindowULong(hwnd, QWL_USER));
    if (self) {
        if (msg == WM_XST_MYNOTIFY) {
            self->processNotify(static_cast<ULONG>(SHORT2FROMMP(mp1)),
                                reinterpret_cast<void *>(mp2));
            return (MRESULT)FALSE;
        }
        if (wmXstCreated && msg == wmXstCreated) {
            self->processCreated();
            return (MRESULT)FALSE;
        }
    }
    return WinDefWindowProc(hwnd, msg, mp1, mp2);
}

} // namespace

QOS2SystemTrayIcon::QOS2SystemTrayIcon() = default;

QOS2SystemTrayIcon::~QOS2SystemTrayIcon()
{
    cleanup();
}

void QOS2SystemTrayIcon::init()
{
    if (!resolveXsystray() || !xstQueryVersion(nullptr, nullptr, nullptr))
        return;

    static bool classRegistered = false;
    if (!classRegistered) {
        if (WinRegisterClass(NULLHANDLE, asPcsz("Qt6.QSystemTrayIcon"), trayWindowProc,
                             CS_FRAME, sizeof(ULONG)))
            classRegistered = true;
    }
    if (!classRegistered)
        return;

    m_hwnd = WinCreateWindow(HWND_DESKTOP, asPcsz("Qt6.QSystemTrayIcon"), nullptr,
                             WS_CLIPSIBLINGS, 0, 0, 1, 1,
                             NULLHANDLE, HWND_TOP, 0, nullptr, nullptr);
    if (!m_hwnd)
        return;
    WinSetWindowULong(m_hwnd, QWL_USER, reinterpret_cast<ULONG>(this));
    addToTray();
}

void QOS2SystemTrayIcon::cleanup()
{
    removeFromTray();
    if (m_hwnd) {
        WinSetWindowULong(m_hwnd, QWL_USER, 0);
        WinDestroyWindow(m_hwnd);
        m_hwnd = NULLHANDLE;
    }
    if (m_icon != NULLHANDLE) {
        WinDestroyPointer(m_icon);
        m_icon = NULLHANDLE;
    }
}

void QOS2SystemTrayIcon::addToTray()
{
    if (!m_hwnd || !xstAddIcon || m_added)
        return;
    if (m_icon == NULLHANDLE && !m_qicon.isNull())
        m_icon = iconToPointer(m_qicon);
    QByteArray tip = m_toolTip.toLocal8Bit();
    const ULONG maxLen = xstMaxTextLen ? xstMaxTextLen() : 512;
    if (maxLen && tip.length() >= static_cast<int>(maxLen))
        tip.truncate(maxLen - 1);
    m_added = xstAddIcon(m_hwnd, 0, m_icon, asPcsz(tip.constData()), WM_XST_MYNOTIFY, 0);
}

void QOS2SystemTrayIcon::removeFromTray()
{
    if (m_added && xstRemoveIcon && m_hwnd)
        xstRemoveIcon(m_hwnd, 0);
    m_added = false;
}

void QOS2SystemTrayIcon::reAddIcons()
{
    m_added = false;
    addToTray();
}

void QOS2SystemTrayIcon::processCreated()
{
    reAddIcons();
}

void QOS2SystemTrayIcon::processNotify(ULONG code, void *data)
{
    switch (code) {
    case XST_IN_MOUSE: {
        auto *msg = static_cast<XSTMOUSEMSG *>(data);
        if (!msg)
            break;
        ActivationReason reason = Unknown;
        switch (msg->ulMouseMsg) {
        case WM_BUTTON1CLICK: reason = Trigger; break;
        case WM_BUTTON1DBLCLK: reason = DoubleClick; break;
        case WM_BUTTON3CLICK: reason = MiddleClick; break;
        default: break;
        }
        if (reason != Unknown)
            emit activated(reason);
        break;
    }
    case XST_IN_CONTEXT: {
        auto *msg = static_cast<XSTCONTEXTMSG *>(data);
        if (!msg)
            break;
        const int displayHeight = QOS2Screen::Height();
        QPoint pos(msg->ptsPointerPos.x,
                   displayHeight - (msg->ptsPointerPos.y + 1));
        QScreen *screen = QGuiApplication::primaryScreen();
        emit contextMenuRequested(pos, screen ? screen->handle() : nullptr);
        emit activated(Context);
        break;
    }
    case XST_IN_WHEEL:
        break;
    default:
        break;
    }
}

void QOS2SystemTrayIcon::updateIcon(const QIcon &icon)
{
    m_qicon = icon;
    HPOINTER replacement = iconToPointer(icon);
    if (replacement == NULLHANDLE)
        return;
    if (m_added && xstReplaceIcon && m_hwnd)
        xstReplaceIcon(m_hwnd, 0, replacement);
    if (m_icon != NULLHANDLE)
        WinDestroyPointer(m_icon);
    m_icon = replacement;
}

void QOS2SystemTrayIcon::updateToolTip(const QString &tooltip)
{
    m_toolTip = tooltip;
    if (!m_added || !xstSetToolTip || !m_hwnd)
        return;
    QByteArray tip = tooltip.toLocal8Bit();
    const ULONG maxLen = xstMaxTextLen ? xstMaxTextLen() : 512;
    if (maxLen && tip.length() >= static_cast<int>(maxLen))
        tip.truncate(maxLen - 1);
    xstSetToolTip(m_hwnd, 0, asPcsz(tip.constData()));
}

void QOS2SystemTrayIcon::updateMenu(QPlatformMenu *menu)
{
    m_menu = menu;
}

QRect QOS2SystemTrayIcon::geometry() const
{
    RECTL rect;
    if (!m_added || !xstQueryRect || !m_hwnd || !xstQueryRect(m_hwnd, 0, &rect))
        return QRect();
    const int displayHeight = QOS2Screen::Height();
    return QRect(QPoint(rect.xLeft, displayHeight - rect.yTop),
                 QPoint(rect.xRight, displayHeight - rect.yBottom));
}

void QOS2SystemTrayIcon::showMessage(const QString &title, const QString &msg,
                                     const QIcon &icon, MessageIcon iconType, int msecs)
{
    Q_UNUSED(title);
    Q_UNUSED(msg);
    Q_UNUSED(icon);
    Q_UNUSED(iconType);
    Q_UNUSED(msecs);
    // xsystray 0.1.1 does not implement balloons. Qt falls back to its own
    // QBalloonTip only on some platforms, so this is intentionally a no-op.
}

bool QOS2SystemTrayIcon::isSystemTrayAvailable() const
{
    return xstQueryVersion && xstQueryVersion(nullptr, nullptr, nullptr);
}

bool QOS2SystemTrayIcon::supportsMessages() const
{
    return false;
}

QT_END_NAMESPACE

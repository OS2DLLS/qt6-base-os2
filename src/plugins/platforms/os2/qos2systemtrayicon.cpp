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
#include <QtCore/QCoreApplication>
#include <QtCore/QDateTime>
#include <QtCore/QDebug>
#include <QtCore/QFile>
#include <QtCore/QHash>
#include <QtCore/QTextStream>

QT_BEGIN_NAMESPACE

namespace {

constexpr ULONG WM_XST_MYNOTIFY = WM_USER + 1000;

inline PCSZ asPcsz(const char *text) { return reinterpret_cast<PCSZ>(text); }

// Original window procedures of the hidden WC_FRAME windows we subclass.
static QHash<HWND, PFNWP> trayOldProcs;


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

    static QLibrary *lib = nullptr;
    if (!lib) {
        const QString local = QCoreApplication::applicationDirPath()
                              + QStringLiteral("/xsystray.dll");
        lib = new QLibrary(QFile::exists(local) ? local : QStringLiteral("xsystray"));
        lib->setLoadHints(QLibrary::ResolveAllSymbolsHint);
        if (!lib->load()) {
            qCWarning(lcQpaWindows, "QSystemTrayIcon: cannot load %s", qPrintable(lib->fileName()));
            os2TrayLog(QStringLiteral("cannot load ") + lib->fileName());
            return false;
        }
        qWarning(lcQpaWindows) << "QSystemTrayIcon: loaded" << lib->fileName();
        os2TrayLog(QStringLiteral("loaded ") + lib->fileName());
    }
    QLibrary *loader = lib;
    auto resolve = [loader](void *&ptr, const char *name) {
        ptr = reinterpret_cast<void *>(loader->resolve(name));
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
        os2TrayLog(QStringLiteral("xsystray API incomplete"));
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

    static PCSZ hdcData[4] = { "Display", NULL, NULL, NULL };
    HDC hdc = DevOpenDC(NULLHANDLE, OD_MEMORY, "*", 4,
                        (PDEVOPENDATA)hdcData, NULLHANDLE);
    if (!hdc) {
        os2TrayLog(QStringLiteral("DevOpenDC failed"));
        return NULLHANDLE;
    }
    SIZEL size = { width, height };
    HPS hps = GpiCreatePS(NULLHANDLE, hdc, &size,
                          PU_PELS | GPIA_ASSOC | GPIT_MICRO);
    if (hps == NULLHANDLE) {
        os2TrayLog(QStringLiteral("GpiCreatePS failed"));
        DevCloseDC(hdc);
        return NULLHANDLE;
    }
    GpiCreateLogColorTable(hps, 0, LCOLF_RGB, 0, 0, NULL);

    HBITMAP color = GpiCreateBitmap(hps, header, CBM_INIT,
                                    reinterpret_cast<PBYTE>(image.bits()),
                                    reinterpret_cast<PBITMAPINFO2>(bmi));
    if (!color) {
        os2TrayLog(QStringLiteral("GpiCreateBitmap color failed"));
        GpiDestroyPS(hps);
        DevCloseDC(hdc);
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
    if (!andMask) {
        os2TrayLog(QStringLiteral("GpiCreateBitmap mask failed"));
        GpiDeleteBitmap(color);
        GpiDestroyPS(hps);
        DevCloseDC(hdc);
        return NULLHANDLE;
    }

    // Apply the AND mask to the color bitmap, as Qt4's toPmHBITMAP() does.
    GpiSetBitmap(hps, color);
    POINTL points[4] = {
        { 0, 0 }, { width - 1, height - 1 },
        { 0, height }, { width, height * 2 }
    };
    points[0].y -= height;
    points[1].y -= height;
    IMAGEBUNDLE bundle = { CLR_TRUE, CLR_FALSE, FM_OVERPAINT, BM_OVERPAINT };
    GpiSetAttrs(hps, PRIM_IMAGE,
                IBB_COLOR | IBB_BACK_COLOR | IBB_MIX_MODE | IBB_BACK_MIX_MODE,
                0, (PBUNDLE)&bundle);
    GpiDrawBits(hps, reinterpret_cast<PBYTE>(combined.bits()),
                reinterpret_cast<PBITMAPINFO2>(bmi), 4, points,
                ROP_SRCAND, BBO_IGNORE);
    GpiSetBitmap(hps, NULLHANDLE);

    POINTERINFO info;
    memset(&info, 0, sizeof(info));
    info.fPointer = FALSE;   // tray icon, not a mouse cursor
    info.hbmColor = color;
    info.hbmPointer = andMask;
    HPOINTER pointer = WinCreatePointerIndirect(HWND_DESKTOP, &info);
    if (!pointer)
        os2TrayLog(QStringLiteral("WinCreatePointerIndirect failed"));

    GpiDeleteBitmap(color);
    GpiDeleteBitmap(andMask);
    GpiDestroyPS(hps);
    DevCloseDC(hdc);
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
    PFNWP oldProc = trayOldProcs.value(hwnd, nullptr);
    if (oldProc)
        return oldProc(hwnd, msg, mp1, mp2);
    return WinDefWindowProc(hwnd, msg, mp1, mp2);
}

} // namespace

void os2TrayLog(const QString &message)
{
    const QString dir = QCoreApplication::applicationDirPath();
    if (!QFile::exists(dir + QStringLiteral("/tray-debug.txt")))
        return;
    QFile log(dir + QStringLiteral("/tray-debug.log"));
    if (log.open(QIODevice::Append | QIODevice::WriteOnly)) {
        QTextStream stream(&log);
        stream << QDateTime::currentDateTime().toString(QStringLiteral("hh:mm:ss"))
               << " " << message << "\n";
    }
}


QOS2SystemTrayIcon::QOS2SystemTrayIcon()
{
    qWarning(lcQpaWindows, "QSystemTrayIcon: OS/2 xsystray backend created");
    os2TrayLog(QStringLiteral("backend created"));
}

QOS2SystemTrayIcon::~QOS2SystemTrayIcon()
{
    cleanup();
}

void QOS2SystemTrayIcon::init()
{
    if (!resolveXsystray())
        return;

    // Use a standard WC_FRAME window and subclass it. Registering a custom
    // class is unreliable here (WinRegisterClass/WinQueryClassInfo may both
    // fail), while a frame window still has the HMQ required by xsystray.
    m_hwnd = WinCreateWindow(HWND_DESKTOP, WC_FRAME, nullptr,
                             WS_CLIPSIBLINGS, 0, 0, 1, 1,
                             NULLHANDLE, HWND_TOP, 0, nullptr, nullptr);
    if (!m_hwnd) {
        os2TrayLog(QStringLiteral("WinCreateWindow failed"));
        return;
    }
    WinSetWindowULong(m_hwnd, QWL_USER, reinterpret_cast<ULONG>(this));
    PFNWP previous = WinSubclassWindow(m_hwnd, trayWindowProc);
    trayOldProcs.insert(m_hwnd, previous);
    os2TrayLog(QStringLiteral("tray window created") + QString::number((quintptr)m_hwnd));
    if (!xstQueryVersion(nullptr, nullptr, nullptr)) {
        qCWarning(lcQpaWindows, "QSystemTrayIcon: xsystray widget not active, waiting for WM_XST_CREATED");
        os2TrayLog(QStringLiteral("widget not active"));
    }
    // Do not add an icon here: QSystemTrayIcon calls init() before
    // updateIcon(), so the real icon is not available yet. updateIcon() will
    // perform the initial add once it has been called.
}

void QOS2SystemTrayIcon::cleanup()
{
    removeFromTray();
    if (m_hwnd) {
        PFNWP previous = trayOldProcs.take(m_hwnd);
        if (previous)
            WinSubclassWindow(m_hwnd, previous);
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
    if (!m_hwnd || !xstAddIcon || m_added) {
        os2TrayLog(QStringLiteral("addToTray skipped"));
        return;
    }
    if (m_icon == NULLHANDLE) {
        // The first setIcon() may not have happened yet; add a neutral
        // placeholder so xstReplaceSysTrayIcon() has an entry to update.
        QPixmap placeholder(16, 16);
        placeholder.fill(Qt::black);
        m_icon = iconToPointer(QIcon(placeholder));
    }
    if (m_icon == NULLHANDLE) {
        qCWarning(lcQpaWindows, "QSystemTrayIcon: failed to create OS/2 pointer");
        os2TrayLog(QStringLiteral("pointer creation failed"));
        return;
    }
    QByteArray tip = m_toolTip.toLocal8Bit();
    const ULONG maxLen = xstMaxTextLen ? xstMaxTextLen() : 512;
    if (maxLen && tip.length() >= static_cast<int>(maxLen))
        tip.truncate(maxLen - 1);
    m_added = xstAddIcon(m_hwnd, 0, m_icon, asPcsz(tip.constData()), WM_XST_MYNOTIFY, 0);
    qWarning(lcQpaWindows) << "QSystemTrayIcon: xstAddIcon hwnd" << m_hwnd
                          << "result" << m_added;
    os2TrayLog(QStringLiteral("xstAddIcon result %1 hwnd %2").arg(m_added).arg((quintptr)m_hwnd));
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
    if (replacement == NULLHANDLE) {
        os2TrayLog(QStringLiteral("iconToPointer failed in updateIcon"));
        return;
    }
    if (!m_added) {
        if (m_icon != NULLHANDLE)
            WinDestroyPointer(m_icon);
        m_icon = replacement;
        addToTray();
        return;
    }
    if (!xstReplaceIcon || !m_hwnd || !xstReplaceIcon(m_hwnd, 0, replacement)) {
        qCWarning(lcQpaWindows, "QSystemTrayIcon: xstReplaceSysTrayIcon failed");
        os2TrayLog(QStringLiteral("replace failed"));
        WinDestroyPointer(replacement);
        return;
    }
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

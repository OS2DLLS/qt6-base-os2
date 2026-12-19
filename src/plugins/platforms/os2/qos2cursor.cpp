/***************************************************************************
**
** Copyright (C) 2019 bww bitwise works GmbH.
** Contact: https://www.qt.io/licensing/
**
** This file is part of the plugins of the Qt Toolkit.
**
** $QT_BEGIN_LICENSE:LGPL$
** Commercial License Usage
** Licensees holding valid commercial Qt licenses may use this file in
** accordance with the commercial license agreement provided with the
** Software or, alternatively, in accordance with the terms contained in
** a written agreement between you and The Qt Company. For licensing terms
** and conditions see https://www.qt.io/terms-conditions. For further
** information use the contact form at https://www.qt.io/contact-us.
**
** GNU Lesser General Public License Usage
** Alternatively, this file may be used under the terms of the GNU Lesser
** General Public License version 3 as published by the Free Software
** Foundation and appearing in the file LICENSE.LGPL3 included in the
** packaging of this file. Please review the following information to
** ensure the GNU Lesser General Public License version 3 requirements
** will be met: https://www.gnu.org/licenses/lgpl-3.0.html.
**
** GNU General Public License Usage
** Alternatively, this file may be used under the terms of the GNU
** General Public License version 2.0 or (at your option) the GNU General
** Public license version 3 or any later version approved by the KDE Free
** Qt Foundation. The licenses are as published by the Free Software
** Foundation and appearing in the file LICENSE.GPL2 and LICENSE.GPL3
** included in the packaging of this file. Please review the following
** information to ensure the GNU General Public License requirements will
** be met: https://www.gnu.org/licenses/gpl-2.0.html and
** https://www.gnu.org/licenses/gpl-3.0.html.
**
** $QT_END_LICENSE$
**
****************************************************************************/

#include "qos2cursor.h"
#include "qos2screen.h"

namespace {

int pointerIdForCursor(Qt::CursorShape shape)
{
    switch (shape) {
    case Qt::ArrowCursor:
    case Qt::UpArrowCursor:
    case Qt::PointingHandCursor:
        return SPTR_ARROW;
    case Qt::CrossCursor:
        return SPTR_MOVE;
    case Qt::WaitCursor:
    case Qt::BusyCursor:
        return SPTR_WAIT;
    case Qt::IBeamCursor:
        return SPTR_TEXT;
    case Qt::SizeVerCursor:
    case Qt::SplitVCursor:
        return SPTR_SIZENS;
    case Qt::SizeHorCursor:
    case Qt::SplitHCursor:
        return SPTR_SIZEWE;
    case Qt::SizeBDiagCursor:
        return SPTR_SIZENESW;
    case Qt::SizeFDiagCursor:
        return SPTR_SIZENWSE;
    case Qt::SizeAllCursor:
    case Qt::OpenHandCursor:
    case Qt::ClosedHandCursor:
    case Qt::DragMoveCursor:
        return SPTR_MOVE;
    case Qt::ForbiddenCursor:
        return SPTR_ILLEGAL;
    case Qt::WhatsThisCursor:
        return SPTR_ICONQUESTION;
    default:
        return SPTR_ARROW;
    }
}

} // namespace

QOS2Cursor::QOS2Cursor()
{
}

#ifndef QT_NO_CURSOR
void QOS2Cursor::changeCursor(QCursor *windowCursor, QWindow *window)
{
    Q_UNUSED(window);

    const Qt::CursorShape shape = windowCursor ? windowCursor->shape() : Qt::ArrowCursor;
    HPOINTER pointer = WinQuerySysPointer(HWND_DESKTOP, pointerIdForCursor(shape), FALSE);
    if (pointer)
        WinSetPointer(HWND_DESKTOP, pointer);
}
#endif

QPoint QOS2Cursor::pos() const
{
    POINTL p;
    WinQueryPointerPos(HWND_DESKTOP, &p);
    // Flip y coordinate.
    return QOS2::ToQPoint(p, QOS2Screen::Height());
}

void QOS2Cursor::setPos(const QPoint &pos)
{
    // Flip y coordinate.
    POINTL p = QOS2::ToPOINTL(pos, QOS2Screen::Height());
    WinSetPointerPos(HWND_DESKTOP, p.x, p.y);
}

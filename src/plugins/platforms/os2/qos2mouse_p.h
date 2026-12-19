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
** and conditions see https://www.qt.io/licensing. For further
** information use the contact form at https://www.qt.io/contact-us.
**
** GNU Lesser General Public License Usage
** Alternatively, this file may be used under the terms of the GNU Lesser
** General Public License version 3 as published by the Free Software
** Foundation and appearing in the file LICENSE.LGPL3 included in the
** packaging of this file. Please review the following information to
** ensure the GNU General Public License requirements will be met:
** https://www.gnu.org/licenses/lgpl-3.0.html.
**
** $QT_END_LICENSE$
**
****************************************************************************/

#ifndef QOS2MOUSE_P_H
#define QOS2MOUSE_P_H

#include <QtCore/QEvent>

QT_BEGIN_NAMESPACE

static inline Qt::MouseButtons qtOS2MouseButtonState(Qt::MouseButtons buttons,
                                                      Qt::MouseButton button,
                                                      QEvent::Type type)
{
    if (type == QEvent::MouseButtonPress)
        buttons |= button;
    else if (type == QEvent::MouseButtonRelease)
        buttons &= ~button;
    return buttons;
}

QT_END_NAMESPACE

#endif // QOS2MOUSE_P_H

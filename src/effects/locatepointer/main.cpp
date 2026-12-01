// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: GPL-2.0-or-later

#include "locatepointer.h"

namespace KWin
{
KWIN_EFFECT_FACTORY_SUPPORTED(LocatePointerEffect, "metadata.json.stripped",
                              return effects->isOpenGLCompositing() || effects->compositingType() == QPainterCompositing;)
}

#include "main.moc"

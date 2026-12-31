// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: GPL-2.0-or-later

#include "shakecursor.h"

namespace KWin
{

KWIN_EFFECT_FACTORY_SUPPORTED(ShakeCursorEffect, "metadata.json.stripped",
                              return effects->isOpenGLCompositing() || effects->compositingType() == QPainterCompositing || effects->compositingType() == XRenderCompositing;)

} // namespace KWin

#include "main.moc"

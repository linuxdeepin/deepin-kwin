// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-2.0-or-later

#include "halo.h"

namespace KWin
{

KWIN_EFFECT_FACTORY_SUPPORTED(HaloEffect,
                              "metadata.json.stripped",
                              return HaloEffect::supported();)

} // namespace KWin

#include "main.moc"

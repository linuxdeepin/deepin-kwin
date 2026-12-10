// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-2.0-or-later

#include "snow.h"

namespace KWin
{

KWIN_EFFECT_FACTORY_SUPPORTED(SnowEffect,
                              "metadata.json.stripped",
                              return SnowEffect::supported();)

} // namespace KWin

#include "main.moc"

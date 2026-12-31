// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-2.0-or-later

#include "rubbery.h"

namespace KWin
{

KWIN_EFFECT_FACTORY_SUPPORTED(RubberyEffect,
                              "metadata.json.stripped",
                              return RubberyEffect::supported();)

} // namespace KWin

#include "main.moc"

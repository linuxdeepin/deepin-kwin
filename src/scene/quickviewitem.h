/*
    SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#pragma once

#include "kwinoffscreenquickview.h"

#include <memory>

namespace KWin
{

class WorkspaceScene;

/**
 * Creates the item that presents the contents of an OffscreenQuickView in the overlay
 * layer of the workspace scene. The scene owns the presentation item and destroys it
 * with the scene, so the returned handle never owns an item the scene has already destroyed.
 *
 * @param texture Whether the view exports its contents as a texture that can be shared
 *        with kwin. Otherwise the view renders into an image and the item presents that
 *        image.
 */
std::unique_ptr<OffscreenQuickViewItem> createQuickViewItem(WorkspaceScene *scene, bool texture);

} // namespace KWin

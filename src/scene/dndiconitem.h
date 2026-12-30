/*
    SPDX-FileCopyrightText: 2022 Vlad Zahorodnii <vlad.zahorodnii@kde.org>

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#pragma once

#include "core/output.h"
#include "kwinglobals.h"
#include "scene/item.h"

namespace KWaylandServer
{
class DragAndDropIcon;
class SurfaceInterface;
}

namespace KWin
{

class SurfaceItemWayland;
class PresentationFeedback;

class DragAndDropIconItem : public Item
{
    Q_OBJECT

public:
    explicit DragAndDropIconItem(KWaylandServer::DragAndDropIcon *icon, Item *parent = nullptr);
    ~DragAndDropIconItem() override;

    KWaylandServer::SurfaceInterface *surface() const;

    void setOutput(Output *output);

private:
    std::unique_ptr<SurfaceItemWayland> m_surfaceItem;
    Output *m_output = nullptr;
};

} // namespace KWin

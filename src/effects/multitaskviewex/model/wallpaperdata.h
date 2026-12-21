/*
    SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#pragma once

#include <QHash>
#include <QString>
#include <QStringList>

namespace KWin
{

/**
 * @brief Compile-time deepin wallpaper DBus endpoints, identical to the legacy multitaskview effect.
 */
namespace WallpaperDBus
{
#ifdef BUILD_ON_V25
inline constexpr char appearanceService[] = "org.deepin.dde.Appearance1";
inline constexpr char appearanceObject[] = "/org/deepin/dde/Appearance1";
inline constexpr char appearanceInterface[] = "org.deepin.dde.Appearance1";
#else
inline constexpr char appearanceService[] = "com.deepin.daemon.Appearance";
inline constexpr char appearanceObject[] = "/com/deepin/daemon/Appearance";
inline constexpr char appearanceInterface[] = "com.deepin.daemon.Appearance";
#endif
}

/**
 * @brief Wallpaper URI used when the appearance service returns nothing.
 */
inline constexpr char fallback_background_name[] = "file:///usr/share/wallpapers/deepin/desktop.jpg";

/**
 * @brief Returns a wallpaper URI, substituting the built-in fallback when none is available.
 * @param uri URI returned by the appearance service, possibly empty.
 * @return The URI when non-empty, otherwise the built-in fallback wallpaper URI.
 */
inline QString workspaceBackgroundOrFallback(const QString &uri)
{
    return uri.isEmpty() ? QLatin1String(fallback_background_name) : uri;
}

using WallpaperMap = QHash<int, QHash<QString, QString>>;

/**
 * @brief Returns the cached clear wallpaper URI of one monitor.
 * @param cache Cached wallpaper URIs, indexed by workspace number and monitor name.
 * @param desktopNum Desktop number.
 * @param monitor Monitor name.
 * @return The URI cached for that monitor, or an empty string when the cache has none.
 */
inline QString wallpaperForMonitor(const WallpaperMap &cache, int desktopNum, const QString &monitor)
{
    const auto desktop = cache.constFind(desktopNum);
    if (desktop == cache.constEnd()) {
        return QString();
    }
    return desktop->value(monitor);
}

/**
 * @brief Tests whether two wallpaper snapshots are identical.
 * @param before Earlier wallpaper map.
 * @param after Later wallpaper map.
 * @return True if both maps compare equal, false otherwise.
 */
inline bool wallpaperSnapshotUnchanged(const WallpaperMap &before,
                                       const WallpaperMap &after)
{
    return before == after;
}

/**
 * @brief Merges freshly fetched wallpaper URIs into the cache in place.
 * @param cache Cache to update; existing entries are overwritten by fetched ones.
 * @param fetched Wallpaper URIs to merge in.
 */
inline void mergeWallpaperCache(WallpaperMap &cache, const WallpaperMap &fetched)
{
    for (auto it = fetched.constBegin(); it != fetched.constEnd(); ++it) {
        for (auto m = it.value().constBegin(); m != it.value().constEnd(); ++m) {
            cache[it.key()][m.key()] = m.value();
        }
    }
}

/**
 * @brief Returns the wallpaper paths that are not bound to any workspace.
 * @param candidates Wallpaper paths to choose from.
 * @param used Wallpaper paths that are already bound to a workspace.
 * @return The candidates not present in used, in their original order.
 */
inline QStringList unusedWallpapers(const QStringList &candidates, const QStringList &used)
{
    QStringList unused;
    unused.reserve(candidates.size());
    for (const QString &path : candidates) {
        if (!used.contains(path)) {
            unused.append(path);
        }
    }
    return unused;
}

/**
 * @brief Wallpaper selection policy for newly created workspaces.
 */
enum class WallpaperPolicy {
    Random,
    Fixed,
};

/**
 * @brief Parses a wallpaper policy name from configuration.
 * @param value Configured policy name.
 * @return The matching policy, falling back to Fixed for unknown or empty values.
 */
inline WallpaperPolicy wallpaperPolicyFromString(const QString &value)
{
    if (value == QLatin1String("random")) {
        return WallpaperPolicy::Random;
    }
    return WallpaperPolicy::Fixed;
}

}

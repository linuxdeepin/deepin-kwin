/*
    KWin - the KDE window manager
    This file is part of the KDE project.

    SPDX-FileCopyrightText: 2019 Roman Gilg <subdiff@gmail.com>

    SPDX-License-Identifier: GPL-2.0-or-later
*/
#pragma once

#include <kwin_export.h>

#include "renderloop.h"

#include <QDebug>
#include <QMatrix4x4>
#include <QObject>
#include <QPointF>
#include <QRect>
#include <QRectF>
#include <QSize>
#include <QSizeF>
#include <QUuid>
#include <QVector>

namespace KWin
{

class CursorSource;
class EffectScreenImpl;
class RenderLoop;
class OutputConfiguration;
class ColorTransformation;

enum class ContentType {
    None = 0,
    Photo = 1,
    Video = 2,
    Game = 3,
};

class KWIN_EXPORT OutputMode
{
friend QDebug operator<<(QDebug dbg, const OutputMode &mode);
public:
    enum class Flag : uint {
        Preferred = 0x1,
    };
    Q_DECLARE_FLAGS(Flags, Flag)

    OutputMode(const QSize &size, uint32_t refreshRate, Flags flags = {});
    virtual ~OutputMode() = default;

    QSize size() const;
    uint32_t refreshRate() const;
    Flags flags() const;

private:
    const QSize m_size;
    const uint32_t m_refreshRate;
    const Flags m_flags;
};

/**
 * Generic output representation.
 */
class KWIN_EXPORT Output : public QObject
{
    Q_OBJECT

public:
    enum class DpmsMode {
        On,
        Standby,
        Suspend,
        Off,
    };
    Q_ENUM(DpmsMode)

    enum class Capability : uint {
        Dpms = 0x1,
        Overscan = 0x2,
        Vrr = 0x4,
        RgbRange = 0x8,
        ScrennBrightness = 0x10,
    };
    Q_DECLARE_FLAGS(Capabilities, Capability)

    enum class SubPixel {
        Unknown,
        None,
        Horizontal_RGB,
        Horizontal_BGR,
        Vertical_RGB,
        Vertical_BGR,
    };
    Q_ENUM(SubPixel)

    enum class RgbRange {
        Automatic = 0,
        Full = 1,
        Limited = 2,
    };
    Q_ENUM(RgbRange)

    struct CtmValue {
        uint16_t r = 0;
        uint16_t g = 0;
        uint16_t b = 0;
        bool operator==(const CtmValue &cv) const;
        bool operator!=(const CtmValue &cv) const;
        operator bool() const;
    };

    struct ColorCurves {
        QVector<quint16> red;
        QVector<quint16> green;
        QVector<quint16> blue;
        bool operator==(const ColorCurves &cc) const;
        bool operator!=(const ColorCurves &cc) const;
        operator bool() const;
    };

    enum class ColorMode : uint32_t {
        Native = 0, // 不使用3D Lut，非FLX机器，可作为ColorMode的无效值
        Photo,      // 使用3D Lut，FLX开机默认
        Adobe,      // 使用3D Lut
        Web,        // 使用3D Lut
        EBook,      // 使用3D Lut
    };
    Q_ENUM(ColorMode);

    struct shm_rp_buffer {
        int64_t fd = -1;        /**< optional fd for data */
        uint32_t maxSize;       /**< max size of data */
        void *data;
    };

    explicit Output(QObject *parent = nullptr);
    ~Output() override;

    void ref();
    void unref();

    /**
     * Maps the specified @a rect from the global coordinate system to the output-local coords.
     */
    QRect mapFromGlobal(const QRect &rect) const;

    /**
     * Maps the specified @a rect from the global coordinate system to the output-local coords.
     */
    QRectF mapFromGlobal(const QRectF &rect) const;

    /**
     * Maps a @a rect in this output coordinates to the global coordinate system.
     */
    QRectF mapToGlobal(const QRectF &rect) const;

    /**
     * Returns a short identifiable name of this output.
     */
    QString name() const;

    /**
     * Returns the identifying uuid of this output.
     *
     * Default implementation returns an empty byte array.
     */
    QUuid uuid() const;

    /**
     * Returns @c true if the output is enabled; otherwise returns @c false.
     */
    bool isEnabled() const;

    /**
     * Returns geometry of this output in device independent pixels.
     */
    QRect geometry() const;

    /**
     * Returns geometry of this output in device independent pixels, without rounding
     */
    QRectF fractionalGeometry() const;

    /**
     * Equivalent to `QRect(QPoint(0, 0), geometry().size())`
     */
    QRect rect() const;

    /**
     * Returns the approximate vertical refresh rate of this output, in mHz.
     */
    int refreshRate() const;

    /**
     * Returns whether this output is connected through an internal connector,
     * e.g. LVDS, or eDP.
     */
    bool isInternal() const;

    /**
     * Returns the ratio between physical pixels and logical pixels.
     *
     * Default implementation returns 1.
     */
    qreal scale() const;

    /**
     * Returns the physical size of this output, in millimeters.
     *
     * Default implementation returns an invalid QSize.
     */
    QSize physicalSize() const;

    /** Returns the resolution of the output.  */
    QSize pixelSize() const;
    QSize modeSize() const;

    QString eisaId() const;

    /**
     * Returns the manufacturer of the screen.
     */
    QString manufacturer() const;
    /**
     * Returns the model of the screen.
     */
    QString model() const;
    /**
     * Returns the serial number of the screen.
     */
    QString serialNumber() const;

    /**
     * Returns the RenderLoop for this output. If the platform does not support per screen
     * rendering, all outputs will share the same render loop.
     */
    virtual RenderLoop *renderLoop() const = 0;

    void inhibitDirectScanout();
    void uninhibitDirectScanout();

    bool directScanoutInhibited() const;

    /**
     * @returns the configured time for an output to dim
     *
     * This allows the backends to coordinate with the front-end the time they
     * allow to decorate the dimming until the display is turned off
     *
     * @see aboutToTurnOff
     */
    static std::chrono::milliseconds dimAnimationTime();

    enum class Transform {
        Normal,
        Rotated90,
        Rotated180,
        Rotated270,
        Flipped,
        Flipped90,
        Flipped180,
        Flipped270
    };
    Q_ENUM(Transform)
    Transform transform() const;

    enum class ChangedFlag {
        Scale = (1 << 0),
        Modes = (1 << 1),
        CurrentMode = (1 << 2),
        Transform = (1 << 3),
        Overscan = (1 << 4),
        DpmsMode = (1 << 5),
        RgbRange = (1 << 6),
        Enable = (1 << 7),
        Brightness = (1 << 8),
        Ctm = (1 << 9),
        ColorCurves = (1 << 10),
        ColorMode = (1 << 11),
        Geometry = (1 << 12)
    };
    Q_DECLARE_FLAGS(ChangedFlags, Output::ChangedFlag)

    ChangedFlags changedFlags() const;
    void applyChanges(const OutputConfiguration &config);

    SubPixel subPixel() const;
    QString description() const;
    Capabilities capabilities() const;
    QByteArray edid() const;
    QList<std::shared_ptr<OutputMode>> modes() const;
    std::shared_ptr<OutputMode> currentMode() const;
    DpmsMode dpmsMode() const;
    virtual void setDpmsMode(DpmsMode mode);

    uint32_t overscan() const;

    /**
     * Returns a matrix that can translate into the display's coordinates system
     */
    static QMatrix4x4 logicalToNativeMatrix(const QRect &rect, qreal scale, Transform transform);

    /**
     * Maps a region from the output's logical coordinates to native pixels, taking the
     * output's scale and transform into account. The infinite region is returned as is.
     */
    QRegion logicalToNativeRegion(const QRegion &region) const;

    void setVrrPolicy(RenderLoop::VrrPolicy policy);
    RenderLoop::VrrPolicy vrrPolicy() const;
    RgbRange rgbRange() const;
    int32_t brightness() const;
    CtmValue ctmValue() const;
    ColorCurves colorCurves() const;
    ColorMode colorModeValue() const;

    ContentType contentType() const;
    void setContentType(ContentType contentType);

    bool isPlaceholder() const;
    bool isNonDesktop() const;
    Transform panelOrientation() const;

    virtual void setColorTransformation(const std::shared_ptr<ColorTransformation> &transformation);

    virtual bool setCursor(CursorSource *source);
    virtual bool moveCursor(const QPoint &position);

    virtual bool isDlink() const
    {
        return false;
    }

    shm_rp_buffer* creatForDumpBuffer(QSize size, void *data = nullptr);

    void destroyForDumpBuffer(shm_rp_buffer* shmbuf);

    void setPosition(QPoint pos);

Q_SIGNALS:
    /**
     * This signal is emitted when the geometry of this output has changed.
     */
    void geometryChanged();
    /**
     * This signal is emitted when the output has been enabled or disabled.
     */
    void enabledChanged();
    /**
     * This signal is emitted when the device pixel ratio of the output has changed.
     */
    void scaleChanged();

    /**
     * Notifies that the display will be dimmed in @p time ms. This allows
     * effects to plan for it and hopefully animate it
     */
    void aboutToTurnOff(std::chrono::milliseconds time);

    /**
     * Notifies that the output has been turned on and the wake can be decorated.
     */
    void wakeUp();

    /**
     * Notifies that the output is about to change configuration based on a
     * user interaction.
     *
     * Be it because it gets a transformation or moved around.
     *
     * Only to be used for effects
     */
    void aboutToChange();

    void doneChanged();

    /**
     * Notifies that the output changed based on a user interaction.
     *
     * Be it because it gets a transformation or moved around.
     *
     * Only to be used for effects
     */
    void changed();

    void currentModeChanged();
    void modesChanged();
    void outputChange(const QRegion &damagedRegion);
    void transformChanged();
    void dpmsModeChanged();
    void capabilitiesChanged();
    void overscanChanged();
    void vrrPolicyChanged();
    void rgbRangeChanged();
    void brightnessChanged();
    void ctmValueChanged();
    void colorCurvesChanged();
    void colorModeChanged();

private:

protected:
    struct Information
    {
        QString name;
        QString manufacturer;
        QString model;
        QString serialNumber;
        QString eisaId;
        QSize physicalSize;
        QByteArray edid;
        SubPixel subPixel = SubPixel::Unknown;
        Capabilities capabilities;
        Transform panelOrientation = Transform::Normal;
        bool internal = false;
        bool placeholder = false;
        bool nonDesktop = false;
    };

    struct State
    {
        QPoint position = QPoint(0, 0);
        qreal scale = 1;
        Transform transform = Transform::Normal;
        QList<std::shared_ptr<OutputMode>> modes;
        std::shared_ptr<OutputMode> currentMode;
        DpmsMode dpmsMode = DpmsMode::On;
        SubPixel subPixel = SubPixel::Unknown;
        bool enabled = false;
        uint32_t overscan = 0;
        RgbRange rgbRange = RgbRange::Automatic;
        int32_t brightness = -1;
        CtmValue ctmValue;
        ColorCurves colorCurves;
        ColorMode colorModeValue = ColorMode::Photo;
    };

    void setInformation(const Information &information);
    void setState(const State &state);

    QSize orientateSize(const QSize &size) const;

    EffectScreenImpl *m_effectScreen = nullptr;
    State m_state;
    Information m_information;
    ChangedFlags m_changedFlags = ChangedFlags();
    QUuid m_uuid;
    int m_directScanoutCount = 0;
    int m_refCount = 1;
    ContentType m_contentType = ContentType::None;
    friend class EffectScreenImpl; // to access m_effectScreen
};

inline QRect Output::rect() const
{
    return QRect(QPoint(0, 0), geometry().size());
}

KWIN_EXPORT QDebug operator<<(QDebug debug, const Output *output);

/**
 * A convenience wrapper around output transforms.
 *
 * This class is backported from the new rendering architecture (upstream 6.1+)
 * while the legacy nested Output::Transform enum remains in place for the
 * existing call sites; OutputTransform provides the conversions between the two.
 */
class KWIN_EXPORT OutputTransform
{
public:
    enum Kind {
        Normal = 0,
        Rotate90 = 1,
        Rotate180 = 2,
        Rotate270 = 3,
        FlipX = 4,
        FlipX90 = 5,
        FlipX180 = 6,
        FlipX270 = 7,
        // aliases
        FlipY = FlipX180,
        FlipY90 = FlipX270,
        FlipY180 = FlipX,
        FlipY270 = FlipX90,
    };

    OutputTransform() = default;
    OutputTransform(Kind kind)
        : m_kind(kind)
    {
    }
    explicit OutputTransform(Output::Transform transform);

    bool operator==(const OutputTransform &other) const = default;

    Kind kind() const;
    OutputTransform inverted() const;

    QSizeF map(const QSizeF &size) const;
    QSize map(const QSize &size) const;
    QRectF map(const QRectF &rect, const QSizeF &bounds) const;
    QRect map(const QRect &rect, const QSize &bounds) const;
    QPointF map(const QPointF &point, const QSizeF &bounds) const;
    QPoint map(const QPoint &point, const QSize &bounds) const;

    OutputTransform combine(OutputTransform other) const;
    QMatrix4x4 toMatrix() const;

    Output::Transform toTransform() const;

private:
    Kind m_kind = Kind::Normal;
};

inline OutputTransform::OutputTransform(Output::Transform transform)
{
    switch (transform) {
    case Output::Transform::Normal:
        m_kind = Kind::Normal;
        break;
    case Output::Transform::Rotated90:
        m_kind = Kind::Rotate90;
        break;
    case Output::Transform::Rotated180:
        m_kind = Kind::Rotate180;
        break;
    case Output::Transform::Rotated270:
        m_kind = Kind::Rotate270;
        break;
    case Output::Transform::Flipped:
        m_kind = Kind::FlipX;
        break;
    case Output::Transform::Flipped90:
        m_kind = Kind::FlipX90;
        break;
    case Output::Transform::Flipped180:
        m_kind = Kind::FlipX180;
        break;
    case Output::Transform::Flipped270:
        m_kind = Kind::FlipX270;
        break;
    }
}

inline Output::Transform OutputTransform::toTransform() const
{
    switch (m_kind) {
    case Kind::Normal:
        return Output::Transform::Normal;
    case Kind::Rotate90:
        return Output::Transform::Rotated90;
    case Kind::Rotate180:
        return Output::Transform::Rotated180;
    case Kind::Rotate270:
        return Output::Transform::Rotated270;
    case Kind::FlipX:
        return Output::Transform::Flipped;
    case Kind::FlipX90:
        return Output::Transform::Flipped90;
    case Kind::FlipX180:
        return Output::Transform::Flipped180;
    case Kind::FlipX270:
        return Output::Transform::Flipped270;
    }
    Q_UNREACHABLE();
}

inline OutputTransform::Kind OutputTransform::kind() const
{
    return m_kind;
}

inline OutputTransform OutputTransform::inverted() const
{
    switch (m_kind) {
    case Kind::Normal:
        return OutputTransform(Kind::Normal);
    case Kind::Rotate90:
        return OutputTransform(Kind::Rotate270);
    case Kind::Rotate180:
        return OutputTransform(Kind::Rotate180);
    case Kind::Rotate270:
        return OutputTransform(Kind::Rotate90);
    case Kind::FlipX:
        return OutputTransform(Kind::FlipX);
    case Kind::FlipX90:
        return OutputTransform(Kind::FlipX90);
    case Kind::FlipX180:
        return OutputTransform(Kind::FlipX180);
    case Kind::FlipX270:
        return OutputTransform(Kind::FlipX270);
    }
    Q_UNREACHABLE();
}

inline QSizeF OutputTransform::map(const QSizeF &size) const
{
    switch (m_kind) {
    case Kind::Normal:
    case Kind::Rotate180:
    case Kind::FlipX:
    case Kind::FlipX180:
        return size;
    default:
        return size.transposed();
    }
}

inline QSize OutputTransform::map(const QSize &size) const
{
    switch (m_kind) {
    case Kind::Normal:
    case Kind::Rotate180:
    case Kind::FlipX:
    case Kind::FlipX180:
        return size;
    default:
        return size.transposed();
    }
}

inline QRectF OutputTransform::map(const QRectF &rect, const QSizeF &bounds) const
{
    switch (m_kind) {
    case Kind::Normal:
        return rect;
    case Kind::Rotate90:
        return QRectF(rect.y(), bounds.width() - (rect.x() + rect.width()), rect.height(), rect.width());
    case Kind::Rotate180:
        return QRectF(bounds.width() - (rect.x() + rect.width()), bounds.height() - (rect.y() + rect.height()), rect.width(), rect.height());
    case Kind::Rotate270:
        return QRectF(bounds.height() - (rect.y() + rect.height()), rect.x(), rect.height(), rect.width());
    case Kind::FlipX:
        return QRectF(bounds.width() - (rect.x() + rect.width()), rect.y(), rect.width(), rect.height());
    case Kind::FlipX90:
        return QRectF(rect.y(), rect.x(), rect.height(), rect.width());
    case Kind::FlipX180:
        return QRectF(rect.x(), bounds.height() - (rect.y() + rect.height()), rect.width(), rect.height());
    case Kind::FlipX270:
        return QRectF(bounds.height() - (rect.y() + rect.height()), bounds.width() - (rect.x() + rect.width()), rect.height(), rect.width());
    }
    Q_UNREACHABLE();
}

inline QRect OutputTransform::map(const QRect &rect, const QSize &bounds) const
{
    switch (m_kind) {
    case Kind::Normal:
        return rect;
    case Kind::Rotate90:
        return QRect(rect.y(), bounds.width() - (rect.x() + rect.width()), rect.height(), rect.width());
    case Kind::Rotate180:
        return QRect(bounds.width() - (rect.x() + rect.width()), bounds.height() - (rect.y() + rect.height()), rect.width(), rect.height());
    case Kind::Rotate270:
        return QRect(bounds.height() - (rect.y() + rect.height()), rect.x(), rect.height(), rect.width());
    case Kind::FlipX:
        return QRect(bounds.width() - (rect.x() + rect.width()), rect.y(), rect.width(), rect.height());
    case Kind::FlipX90:
        return QRect(rect.y(), rect.x(), rect.height(), rect.width());
    case Kind::FlipX180:
        return QRect(rect.x(), bounds.height() - (rect.y() + rect.height()), rect.width(), rect.height());
    case Kind::FlipX270:
        return QRect(bounds.height() - (rect.y() + rect.height()), bounds.width() - (rect.x() + rect.width()), rect.height(), rect.width());
    }
    Q_UNREACHABLE();
}

inline QPointF OutputTransform::map(const QPointF &point, const QSizeF &bounds) const
{
    switch (m_kind) {
    case Kind::Normal:
        return point;
    case Kind::Rotate90:
        return QPointF(point.y(), bounds.width() - point.x());
    case Kind::Rotate180:
        return QPointF(bounds.width() - point.x(), bounds.height() - point.y());
    case Kind::Rotate270:
        return QPointF(bounds.height() - point.y(), point.x());
    case Kind::FlipX:
        return QPointF(bounds.width() - point.x(), point.y());
    case Kind::FlipX90:
        return QPointF(point.y(), point.x());
    case Kind::FlipX180:
        return QPointF(point.x(), bounds.height() - point.y());
    case Kind::FlipX270:
        return QPointF(bounds.height() - point.y(), bounds.width() - point.x());
    }
    Q_UNREACHABLE();
}

inline QPoint OutputTransform::map(const QPoint &point, const QSize &bounds) const
{
    switch (m_kind) {
    case Kind::Normal:
        return point;
    case Kind::Rotate90:
        return QPoint(point.y(), bounds.width() - point.x());
    case Kind::Rotate180:
        return QPoint(bounds.width() - point.x(), bounds.height() - point.y());
    case Kind::Rotate270:
        return QPoint(bounds.height() - point.y(), point.x());
    case Kind::FlipX:
        return QPoint(bounds.width() - point.x(), point.y());
    case Kind::FlipX90:
        return QPoint(point.y(), point.x());
    case Kind::FlipX180:
        return QPoint(point.x(), bounds.height() - point.y());
    case Kind::FlipX270:
        return QPoint(bounds.height() - point.y(), bounds.width() - point.x());
    }
    Q_UNREACHABLE();
}

inline OutputTransform OutputTransform::combine(OutputTransform other) const
{
    // flip bit and rotate bits
    const int flip = (m_kind ^ other.m_kind) & 0x4;
    int rotate;
    if (other.m_kind & 0x4) {
        rotate = (other.m_kind - m_kind) & 0x3;
    } else {
        rotate = (m_kind + other.m_kind) & 0x3;
    }
    return OutputTransform(Kind(flip | rotate));
}

inline QMatrix4x4 OutputTransform::toMatrix() const
{
    QMatrix4x4 matrix;
    switch (m_kind) {
    case Kind::Normal:
        break;
    case Kind::Rotate90:
        matrix.rotate(-90, 0, 0, 1);
        break;
    case Kind::Rotate180:
        matrix.rotate(-180, 0, 0, 1);
        break;
    case Kind::Rotate270:
        matrix.rotate(-270, 0, 0, 1);
        break;
    case Kind::FlipX:
        matrix.scale(-1, 1);
        break;
    case Kind::FlipX90:
        matrix.rotate(-90, 0, 0, 1);
        matrix.scale(-1, 1);
        break;
    case Kind::FlipX180:
        matrix.rotate(-180, 0, 0, 1);
        matrix.scale(-1, 1);
        break;
    case Kind::FlipX270:
        matrix.rotate(-270, 0, 0, 1);
        matrix.scale(-1, 1);
        break;
    }
    return matrix;
}

} // namespace KWin

Q_DECLARE_OPERATORS_FOR_FLAGS(KWin::Output::Capabilities)

/*
    SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#include "backends/virtual/virtual_backend.h"
#include "core/dmabufattributes.h"

#include <QtTest>
#include <drm_fourcc.h>

using namespace KWin;

class TestVirtualBackendDmabuf : public QObject
{
    Q_OBJECT
private Q_SLOTS:
    void testIsVirtual();
    void testCreateDmaBufTextureRequiresEglBackend();
    void testCreateDmaBufInvalidSize();
    void testCreateDmaBufLinear();
    void testNormalizeDmaBufModifier();
};

void TestVirtualBackendDmabuf::testIsVirtual()
{
    VirtualBackend backend(nullptr);
    QVERIFY(backend.isVirtual());
}

void TestVirtualBackendDmabuf::testCreateDmaBufTextureRequiresEglBackend()
{
    VirtualBackend backend(nullptr);
    QVERIFY(!backend.createDmaBufTexture(QSize(64, 64), DRM_FORMAT_ARGB8888, DRM_FORMAT_MOD_LINEAR));
}

void TestVirtualBackendDmabuf::testCreateDmaBufInvalidSize()
{
    VirtualBackend backend(nullptr);
    QVERIFY(!backend.testCreateDmaBuf(QSize(0, 0), DRM_FORMAT_ARGB8888, {DRM_FORMAT_MOD_LINEAR}).has_value());
}

void TestVirtualBackendDmabuf::testCreateDmaBufLinear()
{
    VirtualBackend backend(nullptr);
    const auto params = backend.testCreateDmaBuf(QSize(64, 64), DRM_FORMAT_ARGB8888, {});
    if (!params) {
        QSKIP("No accessible DRM render node for the virtual backend");
    }
    QCOMPARE(params->width, 64);
    QCOMPARE(params->height, 64);
    QCOMPARE(params->format, quint32(DRM_FORMAT_ARGB8888));
    QCOMPARE(params->modifier, quint64(DRM_FORMAT_MOD_LINEAR));
    QVERIFY(params->planeCount >= 1);

    const auto normalized = backend.testCreateDmaBuf(QSize(64, 64), DRM_FORMAT_ARGB8888, {DRM_FORMAT_MOD_INVALID});
    QVERIFY(normalized.has_value());
    QCOMPARE(normalized->modifier, quint64(DRM_FORMAT_MOD_LINEAR));
}

void TestVirtualBackendDmabuf::testNormalizeDmaBufModifier()
{
    QCOMPARE(normalizeDmaBufModifier(DRM_FORMAT_MOD_INVALID), quint64(DRM_FORMAT_MOD_LINEAR));
    QCOMPARE(normalizeDmaBufModifier(DRM_FORMAT_MOD_LINEAR), quint64(DRM_FORMAT_MOD_LINEAR));
    QCOMPARE(normalizeDmaBufModifier(0x0100000000000001ULL), quint64(0x0100000000000001ULL));
}

QTEST_GUILESS_MAIN(TestVirtualBackendDmabuf)

#include "test_virtual_backend_dmabuf.moc"

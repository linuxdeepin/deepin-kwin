#version 140

// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-2.0-or-later
//
// 每片雪花是一个四边形，texcoord0 是 [-1,1] 的归一化坐标（几何里已经烘焙了
// 半径与自转），所以这里只需要画形状。

in vec2 texcoord0;
out vec4 fragColor;

uniform float u_alpha;
// 抗锯齿宽度（归一化），由 C++ 端按雪花半径换算成约一个设备像素。
uniform float u_aa;
uniform float u_branchLength;
uniform float u_branchWidth;
uniform float u_glow;
// 1 表示画黏连组合里的连接线。
uniform float u_line;



float segment(vec2 p, vec2 a, vec2 b, float width)
{
    vec2 pa = p - a;
    vec2 ba = b - a;
    float h = clamp(dot(pa, ba) / max(dot(ba, ba), 1e-6), 0.0, 1.0);
    return length(pa - ba * h) - width;
}

// 六角晶体：三条镜像轴上的主枝 + 每枝两条侧枝 + 扁六边形核心。
float flakeShape(vec2 p)
{
    if (length(p) > 1.0) {
        return 0.0;
    }

    float aa = clamp(u_aa, 0.004, 0.35);
    float arm = 1e9;
    for (int k = 0; k < 3; ++k) {
        float a = float(k) * 1.0471975512;
        vec2 axis = vec2(cos(a), sin(a));
        float along = abs(dot(p, axis));
        float across = abs(dot(p, vec2(-axis.y, axis.x)));
        arm = min(arm, across - mix(u_branchWidth, u_branchWidth * 0.4, along));
        for (int j = 0; j < 2; ++j) {
            float at = 0.55 + 0.23 * float(j);
            vec2 root = axis * at;
            vec2 tipA = root + vec2(cos(a + 0.9), sin(a + 0.9)) * u_branchLength;
            vec2 tipB = root + vec2(cos(a - 0.9), sin(a - 0.9)) * u_branchLength;
            arm = min(arm, segment(p, root, tipA, u_branchWidth * 0.55));
            arm = min(arm, segment(p, root, tipB, u_branchWidth * 0.55));
        }
    }

    float shaft = 1.0 - smoothstep(-aa, aa, arm);
    float core = 1.0 - smoothstep(-aa, aa, length(p) - 0.14);
    float halo = u_glow * 0.35 * (1.0 - smoothstep(0.15, 1.0, length(p)));
    return clamp(max(shaft, core) + halo, 0.0, 1.0);
}

// 连接线：texcoord 的 x 沿线、y 横跨，用窄带画一条细冰棱。
float lineShape(vec2 p)
{
    float aa = clamp(u_aa * 2.0, 0.01, 0.6);
    float across = 1.0 - smoothstep(1.0 - aa, 1.0, abs(p.y));
    float along = 1.0 - smoothstep(0.82, 1.0, abs(p.x));
    return across * along;
}

void main()
{
    float shape = (u_line > 0.5) ? lineShape(texcoord0) : flakeShape(texcoord0);
    if (shape <= 0.002) {
        discard;
    }

    float alpha = shape * u_alpha;
    fragColor = vec4(vec3(0.94, 0.97, 1.0) * alpha, alpha);
}

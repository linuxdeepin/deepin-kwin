#version 140

uniform sampler2D texUnit;
uniform vec2 halfpixel;
uniform float offset;
uniform vec4 box;
uniform vec4 innerBox;
uniform float cornerRadius;
uniform float innerRadius;
uniform float opacity;

in vec2 uv;
in vec2 vertex;

out vec4 fragColor;

float sdfRoundedBox(vec2 position, vec2 center, vec2 extents, float radius)
{
    vec2 q = abs(position - center) - extents + vec2(radius);
    return min(max(q.x, q.y), 0.0) + length(max(q, 0.0)) - radius;
}

void main(void)
{
    // Last dual Kawase upsample step, sampling the half resolution level.
    vec4 sum = texture(texUnit, uv + vec2(-halfpixel.x * 2.0, 0.0) * offset);
    sum += texture(texUnit, uv + vec2(-halfpixel.x, halfpixel.y) * offset) * 2.0;
    sum += texture(texUnit, uv + vec2(0.0, halfpixel.y * 2.0) * offset);
    sum += texture(texUnit, uv + vec2(halfpixel.x, halfpixel.y) * offset) * 2.0;
    sum += texture(texUnit, uv + vec2(halfpixel.x * 2.0, 0.0) * offset);
    sum += texture(texUnit, uv + vec2(halfpixel.x, -halfpixel.y) * offset) * 2.0;
    sum += texture(texUnit, uv + vec2(0.0, -halfpixel.y * 2.0) * offset);
    sum += texture(texUnit, uv + vec2(-halfpixel.x, -halfpixel.y) * offset) * 2.0;
    vec4 blurred = sum / 12.0;

    float fOuter = sdfRoundedBox(vertex, box.xy, box.zw, cornerRadius);
    float fInner = sdfRoundedBox(vertex, innerBox.xy, innerBox.zw, innerRadius);
    // One device pixel of anti-aliasing at each rounded edge.
    float outerWeight = clamp(0.5 - fOuter, 0.0, 1.0);
    float innerWeight = clamp(0.5 - fInner, 0.0, 1.0);
    float weight = outerWeight * (1.0 - innerWeight) * opacity;

    fragColor = vec4(blurred.rgb * weight, weight);
}

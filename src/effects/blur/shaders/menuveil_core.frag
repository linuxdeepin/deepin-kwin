#version 140

uniform sampler2D texUnit;
uniform vec2 kernelStep;
uniform vec4 box;
uniform float cornerRadius;
uniform float maxDistance;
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
    // 3x3 binomial kernel: a short blur, not the dual Kawase pyramid.
    vec4 sum = texture(texUnit, uv) * 4.0;
    sum += (texture(texUnit, uv + vec2(kernelStep.x, 0.0)) + texture(texUnit, uv - vec2(kernelStep.x, 0.0))) * 2.0;
    sum += (texture(texUnit, uv + vec2(0.0, kernelStep.y)) + texture(texUnit, uv - vec2(0.0, kernelStep.y))) * 2.0;
    sum += texture(texUnit, uv + kernelStep);
    sum += texture(texUnit, uv - kernelStep);
    sum += texture(texUnit, uv + vec2(kernelStep.x, -kernelStep.y));
    sum += texture(texUnit, uv + vec2(-kernelStep.x, kernelStep.y));
    vec4 blurred = sum / 16.0;

    float f = sdfRoundedBox(vertex, box.xy, box.zw, cornerRadius);
    float t = clamp(f / maxDistance, 0.0, 1.0);
    float weight = (f <= 0.0) ? 0.0 : (1.0 - t);
    weight *= opacity;

    float saturation = mix(0.88, 1.0, t);
    float luma = dot(blurred.rgb, vec3(0.2126, 0.7152, 0.0722));
    vec3 veiled = mix(vec3(luma), blurred.rgb, saturation);
    fragColor = vec4(veiled * weight, weight);
}

#version 140

uniform sampler2D texUnit;
uniform vec2 halfpixel;
uniform float offset;

in vec2 uv;

out vec4 fragColor;

// Dual Kawase downsample: a 5-tap tent that halves the texture size each pass.
void main(void)
{
    vec4 sum = texture(texUnit, uv) * 4.0;
    sum += texture(texUnit, uv - halfpixel.xy * offset);
    sum += texture(texUnit, uv + halfpixel.xy * offset);
    sum += texture(texUnit, uv + vec2(halfpixel.x, -halfpixel.y) * offset);
    sum += texture(texUnit, uv - vec2(halfpixel.x, -halfpixel.y) * offset);

    fragColor = sum / 8.0;
}

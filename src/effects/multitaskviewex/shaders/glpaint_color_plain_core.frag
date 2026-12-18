#version 140
uniform vec4 color;
uniform float opacity;
in vec2 vUV;
in vec2 vPos;
out vec4 fragColor;

void main(void)
{
    float a = color.a * opacity;
    fragColor = vec4(color.rgb * a, a);
}

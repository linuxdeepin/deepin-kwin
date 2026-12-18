#version 140
uniform sampler2D tex;
uniform float opacity;
in vec2 vUV;
in vec2 vPos;
out vec4 fragColor;

void main(void)
{
    fragColor = texture(tex, vUV) * opacity;
}

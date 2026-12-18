uniform vec4 color;
uniform float opacity;
varying vec2 vUV;
varying vec2 vPos;

void main(void)
{
    float a = color.a * opacity;
    gl_FragColor = vec4(color.rgb * a, a);
}

uniform sampler2D tex;
uniform float opacity;
varying vec2 vUV;
varying vec2 vPos;

void main(void)
{
    gl_FragColor = texture2D(tex, vUV) * opacity;
}

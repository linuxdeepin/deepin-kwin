#version 140

uniform sampler2D texUnit;
uniform vec2 kernelStep;

in vec2 uv;

out vec4 fragColor;

// Separable Gaussian blur, sigma = 2.0 logical px, radius = ceil(3 * sigma) = 6.
// The 13-tap kernel is folded into 7 bilinear fetches: the center tap plus three
// symmetric pairs sampled at offsets 1.40733, 3.29421 and 5.20181 tap steps.
// Folding is exact only when 1 tap = 1 texel (scale == 1); for scale > 1 the
// samples land between texels, giving roughly -1.9% effective sigma (e.g. 2x).
// Pair weights are w1 + w2: 0.29732251, 0.09184834 and 0.01099133.
void main(void)
{
    vec4 sum = texture(texUnit, uv) * 0.19967563;
    sum += texture(texUnit, uv + kernelStep * 1.40733) * 0.29732251;
    sum += texture(texUnit, uv - kernelStep * 1.40733) * 0.29732251;
    sum += texture(texUnit, uv + kernelStep * 3.29421) * 0.09184834;
    sum += texture(texUnit, uv - kernelStep * 3.29421) * 0.09184834;
    sum += texture(texUnit, uv + kernelStep * 5.20181) * 0.01099133;
    sum += texture(texUnit, uv - kernelStep * 5.20181) * 0.01099133;
    fragColor = sum;
}

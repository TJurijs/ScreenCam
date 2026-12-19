// Each thread packs a 4x2 luma tile and its two 2x2 chroma samples.
// R32_UINT lets us write the entire NV12 buffer in one pass, even on
// hardware without native NV12 UAV or RGB-to-NV12 video processor support.
Texture2D<float4> image : register(t0);
SamplerState linearClamp : register(s0);
RWTexture2D<uint> nv12 : register(u0);

cbuffer Layout : register(b0) {
    float2 offset;
    float2 fitSize;
};

float3 colorAt(float2 pixel) {
    float2 uv = (pixel + 0.5 - offset) / fitSize;
    if (any(uv < 0) || any(uv >= 1)) return 0;
    return image.SampleLevel(linearClamp, uv, 0).rgb;
}

// BT.709, limited range. Input is nonlinear SDR RGB.
uint packY(float3 a, float3 b, float3 c, float3 d) {
    const float3 weights = 219.0 * float3(0.2126, 0.7152, 0.0722);
    uint4 y = (uint4)round(16 + float4(dot(a, weights), dot(b, weights),
                                      dot(c, weights), dot(d, weights)));
    return y.x | (y.y << 8) | (y.z << 16) | (y.w << 24);
}

uint packUV(float3 rgb) {
    float y = dot(rgb, float3(0.2126, 0.7152, 0.0722));
    uint2 uv = (uint2)round(128 + 112 * (rgb.br - y) / float2(0.9278, 0.7874));
    return uv.x | (uv.y << 8);
}

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID) {
    if (id.x >= 480 || id.y >= 540) return;
    uint2 p = id.xy * uint2(4, 2);
    float3 a = colorAt(p);
    float3 b = colorAt(p + uint2(1, 0));
    float3 c = colorAt(p + uint2(2, 0));
    float3 d = colorAt(p + uint2(3, 0));
    float3 e = colorAt(p + uint2(0, 1));
    float3 f = colorAt(p + uint2(1, 1));
    float3 g = colorAt(p + uint2(2, 1));
    float3 h = colorAt(p + uint2(3, 1));

    nv12[uint2(id.x, p.y)] = packY(a, b, c, d);
    nv12[uint2(id.x, p.y + 1)] = packY(e, f, g, h);
    uint left = packUV(0.25 * (a + b + e + f));
    uint right = packUV(0.25 * (c + d + g + h));
    nv12[uint2(id.x, 1080 + id.y)] = left | (right << 16);
}

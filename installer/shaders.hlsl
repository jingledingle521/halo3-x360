// The installer draws one textured quad: the screen the CPU composes (installer.cpp). Compiled by installer/build.sh
// with the XDK's fxc (entry points vs_main and ps_main).
struct vertex { float2 position : POSITION; float2 uv : TEXCOORD0; };
struct pixel { float4 position : POSITION; float2 uv : TEXCOORD0; };

pixel vs_main(vertex v)
{
    pixel p;
    p.position = float4(v.position, 0.0f, 1.0f);
    p.uv = v.uv;
    return p;
}

sampler screen_texture : register(s0);

float4 ps_main(pixel p) : COLOR
{
    return tex2D(screen_texture, p.uv);
}

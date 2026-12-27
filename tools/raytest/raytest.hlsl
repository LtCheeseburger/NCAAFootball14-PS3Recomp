// One ray per pixel from the recorded depth to the sun. Shader model 6.5, compiled by build.bat; no part of the game.
RaytracingAccelerationStructure scene : register(t0);
Texture2D<float> depth : register(t1);
RWTexture2D<uint> mask : register(u0);
cbuffer C : register(b0) { float4 world[4], lens, sun; uint2 size; uint every; float lift; };

float3 at(int2 p, out float away)
{
    p = clamp(p, int2(0, 0), int2(size) - 1);
    away = lens.y / (lens.x + 1 - 2 * depth[p]);
    const float2 n = ((p + 0.5) / size * 2 - 1) * float2(1, -1) / lens.zw;
    return world[3].xyz + (n.x * world[0].xyz + n.y * world[1].xyz - world[2].xyz) * away;
}

[numthreads(8, 8, 1)]
void main(uint2 id : SV_DispatchThreadID)
{
    if (any(id >= size)) return;
    float z, a, b;
    if (depth[id] >= 0.9999999) { mask[id] = 2; return; }     // sky
    const float3 p = at(id, z), r = at(id + int2(1, 0), a), l = at(id - int2(1, 0), b);
    const float3 dx = abs(a - z) < abs(b - z) ? r - p : p - l;
    const float3 d = at(id + int2(0, 1), a), u = at(id - int2(0, 1), b);
    const float3 dy = abs(a - z) < abs(b - z) ? d - p : p - u;
    float3 n = cross(dy, dx);
    n = dot(n, n) > 1e-20 ? normalize(n) : normalize(world[3].xyz - p);    // the edge of the picture has no neighbour
    if (dot(n, world[3].xyz - p) < 0) n = -n;
    RayDesc ray;
    ray.Origin = p + n * (lift + z * 0.0005); ray.Direction = sun.xyz; ray.TMin = lift; ray.TMax = 2000;
    RayQuery<RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH | RAY_FLAG_FORCE_OPAQUE> q;
    q.TraceRayInline(scene, RAY_FLAG_NONE, 0xFF, ray);
    q.Proceed();
    mask[id] = q.CommittedStatus() != COMMITTED_TRIANGLE_HIT ? 3 : q.CommittedInstanceID();       // 0 the stadium, 1 something that moves, 3 lit
}

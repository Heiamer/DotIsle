#define D2D_ENTRY Crystal
#define D2D_FULL_SHADER
#define D2D_INPUT_COUNT 1
#define D2D_INPUT0_SIMPLE
#define D2D_REQUIRES_SCENE_POSITION
#include "d2d1effecthelpers.hlsli"

cbuffer Frame : register(b0) {
    float2 extent;
    float radius, scale;
    float age, rippleAge;
    float2 cover;
    float alternate, coverRadius;
    float2 padding;
};

float wave(float distanceFromCover, float seconds, float reach) {
    float phase = seconds / 0.685;
    if (phase < 0 || phase >= 1) return 0;
    float front = lerp(coverRadius, reach, phase * (1.4 - 0.4 * phase));
    float offset = (distanceFromCover - front) / min(front * 0.72, 96.0);
    float brightness = 0.025 * saturate((offset + 1.25) / 0.40);
    brightness = lerp(brightness, 0.095, saturate((offset + 0.85) / 0.40));
    brightness = lerp(brightness, 0.175, saturate((offset + 0.45) / 0.30));
    brightness = lerp(brightness, 0.190, saturate((offset + 0.15) / 0.15));
    brightness = lerp(brightness, 0.130, saturate(offset / 0.18));
    brightness = lerp(brightness, 0.032, saturate((offset - 0.18) / 0.22));
    brightness *= 1.0 - saturate((offset - 0.40) / 0.20);
    return brightness * saturate(phase / 0.09) * (1.0 - phase * phase);
}

D2D_PS_ENTRY(Crystal) {
    float2 pos = D2DGetScenePosition().xy / scale - float2(240.0 - extent.x * 0.5, 14.0);
    float2 uv = pos / extent;
    float2 delta = abs(pos - extent * 0.5) - extent * 0.5 + radius;
    float edge = length(max(delta, 0.0)) + min(max(delta.x, delta.y), 0.0) - radius;
    float pixelDistance = edge * scale;
    float halfWidth = 0.72 * max(1.0, fwidth(pixelDistance));
    float coverage = 1.0 - smoothstep(-halfWidth, halfWidth, pixelDistance);
    if (coverage <= 0) return 0;
    float3 art = D2DGetInput(0).rgb;
    art = lerp(art, art.gbr, alternate);
    float luma = dot(art, float3(0.2126, 0.7152, 0.0722));
    float3 tint = saturate(lerp(luma.xxx, art, 2.35) * 0.58);
    float4 smoke = lerp(float4(0,0,0,245), float4(4,4,6,209), saturate(uv.y / 0.3));
    smoke = lerp(smoke, float4(12,12,14,133), saturate((uv.y - 0.3) / 0.3));
    smoke = lerp(smoke, float4(16,16,18,87), saturate((uv.y - 0.6) / 0.4)) / 255.0;
    float3 color = tint * 0.54;
    float energy = 1.0 - smoothstep(7.1, 8.0, age);
    float3 light = 0;
    if (energy > 0.0) {
        float theta = atan2(uv.y - 0.5, uv.x - 0.5);
        float first = pow(saturate(0.5 + 0.5 * cos(theta - age * 1.75)), 5.0);
        float second = pow(saturate(0.5 + 0.5 * cos(theta + age * 1.22 + 2.1)), 4.0);
        float3 hue = saturate(tint * 2.5 + 0.15);
        light = (first * hue + second * hue.gbr + first * second * hue.brg)
              * (0.68 * exp(edge / 10.0) + 0.36 * exp(edge / 1.5)) * energy;
    }
    color = lerp(color, smoke.rgb, smoke.a) + light / (1.0 + light);
    if (rippleAge < 0.820) {
        float dist = length(pos - cover);
        float reach = length(max(cover, extent - cover));
        color = lerp(color, 1.0.xxx, wave(dist, rippleAge, reach));
        color = lerp(color, 1.0.xxx, wave(dist, rippleAge - 0.135, reach) * 0.36);
        float attack = saturate(rippleAge / 0.125);
        float decay = saturate((rippleAge - 0.125) / 0.695);
        float drift = decay * (2 - decay);
        float intensity = smoothstep(0, 1, attack) * (1 - smoothstep(0, 1, decay));
        float bloom = length(pos - cover - float2(87,48)*drift) / (38 + 55*attack + 41*drift);
        float glow = lerp(0.47, 0.31, saturate(bloom/0.35));
        glow = lerp(glow, 0.09, saturate((bloom-0.35)/0.35));
        color = lerp(color, 1.0.xxx, glow * (1 - saturate((bloom-0.7)/0.3)) * intensity);
    }
    float scrim = smoothstep(cover.x, cover.x + 34.0, pos.x) * (1.0 - smoothstep(0.65, 0.96, uv.x));
    color *= 1.0 - 0.53 * scrim;
    float inside = 1.0 - smoothstep(-halfWidth, halfWidth, pixelDistance + 1.0);
    float rim = saturate((coverage - inside) / max(coverage, 0.0001));
    color = lerp(color, 1.0.xxx, 0.14 * rim);
    float alpha = lerp(0.68, 1.0, smoke.a) * coverage;
    return float4(saturate(color) * alpha, alpha);
}

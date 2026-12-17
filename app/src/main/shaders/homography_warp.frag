#version 450

layout(location = 0) in vec2 vUV;
layout(location = 0) out vec4 outColor;

layout(set = 0, binding = 0) uniform sampler2D uPrevTex;
layout(set = 0, binding = 1) uniform sampler2D uCurrTex;

layout(std430, set = 0, binding = 2) readonly buffer MotionState {
    float flowX;
    float flowY;
    float meanAbsDiff;
    uint  sceneCut;
    uint  conflictTiles;
} uMotion;

layout(std140, set = 0, binding = 3) uniform HudBlock {
    vec4 rects[16]; // (x0, y0, x1, y1)
    uint count;
} uHud;

layout(push_constant) uniform WarpPush {
    float alpha;   // +0.5 for forward extrapolation (N -> N+0.5)
    int   mode;    // 0 = TRANSPARENT_BYPASS, 1 = ZERO_LAG_120, 2 = OPAQUE_120, 3 = HUD_DEBUG
} pc;

bool isInsideHud(vec2 uv) {
    for (uint i = 0u; i < uHud.count && i < 16u; ++i) {
        vec4 r = uHud.rects[i];
        if (uv.x >= r.x && uv.x <= r.z && uv.y >= r.y && uv.y <= r.w) {
            return true;
        }
    }
    return false;
}

void main() {
    // Mode 0 (Even 120Hz VSync in ZERO_LAG_120): fully transparent so native game frame shows with 0ms lag
    if (pc.mode == 0) {
        outColor = vec4(0.0, 0.0, 0.0, 0.0);
        return;
    }

    vec4 currReal = texture(uCurrTex, vUV);
    vec2 flow = vec2(uMotion.flowX, uMotion.flowY);
    float flowMag = length(flow);

    // In ZERO_LAG_120 mode, if scene is static or cut, stay 100% transparent (ZERO flicker on menus/static scenes!)
    if (pc.mode == 1 && (uMotion.sceneCut != 0u || flowMag < 0.0008)) {
        outColor = vec4(0.0, 0.0, 0.0, 0.0);
        return;
    }

    // In OPAQUE_120 mode, on scene cut or real-frame slot (alpha == 0), draw crisp real frame
    if (uMotion.sceneCut != 0u || pc.alpha < 0.01) {
        outColor = vec4(currReal.rgb, 1.0);
        return;
    }

    // Static HUD Mask: keep scoreboard, minimap, and touch controls locked (zero warp)
    if (isInsideHud(vUV)) {
        if (pc.mode == 3) {
            outColor = mix(currReal, vec4(0.13, 0.85, 0.35, 1.0), 0.35);
        } else {
            outColor = vec4(currReal.rgb, 1.0);
        }
        return;
    }

    // Forward Extrapolation (+8.33ms)
    vec2 uvExtrap = vUV - flow * pc.alpha;
    if (uvExtrap.x < 0.0 || uvExtrap.x > 1.0 || uvExtrap.y < 0.0 || uvExtrap.y > 1.0) {
        outColor = vec4(currReal.rgb, 1.0);
        return;
    }

    vec4 extrapColor = texture(uCurrTex, uvExtrap);
    outColor = vec4(extrapColor.rgb, 1.0);
}

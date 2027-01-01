#version 450
// F6 recording (vk_rec.c): the presented picture as BT.709 video range luma (misc.x 0) or chroma at half size (misc.x 1), from sharp.y x sharp.y points a pixel
layout(location = 0) in vec2 uv;
layout(location = 0) out vec4 o;
layout(set = 0, binding = 0) uniform sampler2D src;
layout(push_constant) uniform PC { vec4 rect; vec4 misc; vec4 sharp; } pc;   // present.vert's

void main() {
    int n = max(int(pc.sharp.y), 1);
    vec2 dx = dFdx(uv) / n, dy = dFdy(uv) / n; vec3 c = vec3(0.0);
    for (int y = 0; y < n; y++) for (int x = 0; x < n; x++) c += clamp(texture(src, uv + dx * (x - 0.5 * (n - 1)) + dy * (y - 0.5 * (n - 1))).rgb, 0.0, 1.0);
    c /= float(n * n);
    if (pc.misc.x < 0.5) o = vec4(16.0 / 255.0 + dot(c, vec3(0.2126, 0.7152, 0.0722)) * (219.0 / 255.0));
    else o = vec4(128.0 / 255.0 + dot(c, vec3(-0.1146, -0.3854, 0.5)) * (224.0 / 255.0), 128.0 / 255.0 + dot(c, vec3(0.5, -0.4542, -0.0458)) * (224.0 / 255.0), 0.0, 0.0);
}

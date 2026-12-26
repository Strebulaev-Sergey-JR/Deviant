#version 450
// A batch of sprites all over the picture, each a tenth to a quarter of it wide.
layout(push_constant) uniform Batch { vec4 color; vec2 texel; float seed; float size; } batch;
layout(location = 0) out vec2 at;

float any(float n)
{
    return fract(sin(n * 12.9898 + batch.seed * 78.233) * 43758.5453);
}

void main()
{
    int sprite = gl_VertexIndex / 6;
    int corner = gl_VertexIndex % 6;
    at = vec2(corner == 1 || corner == 2 || corner == 4 ? 1.0 : 0.0, corner == 2 || corner == 4 || corner == 5 ? 1.0 : 0.0);
    vec2 size = batch.size * (vec2(0.1, 0.15) + 0.15 * any(float(sprite)));
    vec2 place = vec2(any(float(sprite) + 0.3), any(float(sprite) + 0.6)) * (1.0 + size) - size;
    gl_Position = vec4((place + at * size) * 2.0 - 1.0, 0.0, 1.0);
}

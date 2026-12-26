#version 450
layout(push_constant) uniform Batch { vec4 color; vec2 texel; float seed; float size; } batch;
layout(set = 0, binding = 0) uniform sampler2D picture;
layout(location = 0) in vec2 at;
layout(location = 0) out vec4 color;

void main()
{
    color = texture(picture, at) * batch.color;
    color.rgb *= color.a;
}

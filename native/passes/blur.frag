#version 450
// Nine places in one direction by five looks.
layout(push_constant) uniform Batch { vec4 color; vec2 texel; float seed; float size; } batch;
layout(set = 0, binding = 0) uniform sampler2D picture;
layout(location = 0) in vec2 at;
layout(location = 0) out vec4 color;

void main()
{
    vec2 near = batch.texel * 1.3846153846, far = batch.texel * 3.2307692308;
    color = texture(picture, at) * 0.2270270270
          + (texture(picture, at + near) + texture(picture, at - near)) * 0.3162162162
          + (texture(picture, at + far) + texture(picture, at - far)) * 0.0702702703;
}

#version 450
// What games do last with a picture: colours, contrast and darker edges.
layout(set = 0, binding = 0) uniform sampler2D picture;
layout(location = 0) in vec2 at;
layout(location = 0) out vec4 color;

void main()
{
    vec3 c = texture(picture, at).rgb;
    c = c * c * (3.0 - 2.0 * c);
    float light = dot(c, vec3(0.2126, 0.7152, 0.0722));
    c = mix(vec3(light), c, 1.2) * vec3(1.02, 1.0, 0.96);
    vec2 edge = at * (1.0 - at.yx);
    color = vec4(c * pow(edge.x * edge.y * 15.0, 0.2), 1.0);
}

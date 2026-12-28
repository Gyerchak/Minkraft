layout(push_constant) uniform Constants {
    mat4 vp;
    vec4 offset; // position in eye space, winter coverage
    vec4 sun;    // direction, daylight
    vec4 params; // animation seconds, fog range, curvature radius, cloud state
    vec4 extra;  // target, crack stage
} pc;
vec3 horizon(){
    return mix(vec3(.085,.123,.205),vec3(.78,.885,.915),pc.sun.w)
         + vec3(.23,.05,-.10)*sin(pc.sun.w*3.14159);
}

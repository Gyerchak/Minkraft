#version 450
#extension GL_GOOGLE_include_directive : require
#include "common.glsl"
layout(location=0) in vec3 position;
layout(location=1) in vec4 color;
layout(location=2) in uint info;
#ifdef MK_BATCH
layout(location=3) in vec3 drawOffset;
#endif
layout(location=0) out vec3 pos;
layout(location=1) out vec2 uv;
layout(location=2) flat out vec3 tint;
layout(location=3) flat out uint flags;
void main(){
    flags=info; tint=color.rgb;
#ifdef MK_BATCH
    pos=position+drawOffset;
#else
    pos=position+pc.offset.xyz;
#endif
    uint face=(info>>8)&7;
    uv=face<2?vec2(position.z,-position.y):face<4?position.xz:vec2(position.x,-position.y);
    vec3 p=pos;
    // Use the rationalized sagitta to avoid subtracting two planet-sized floats.
    if(pc.params.z>0.) {
        float d2=dot(p.xz,p.xz);
        p.y-=d2/(pc.params.z+sqrt(max(1.,pc.params.z*pc.params.z-d2)));
    }
    gl_Position=pc.vp*vec4(p,1.);
}

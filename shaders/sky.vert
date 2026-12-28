#version 450
#extension GL_GOOGLE_include_directive : require
#include "common.glsl"
layout(location=0) out vec3 ray;
layout(location=1) out vec2 clip;
void main(){
    clip=vec2((gl_VertexIndex<<1)&2,gl_VertexIndex&2)*2.-1.;
    ray=(inverse(pc.vp)*vec4(clip,1.,1.)).xyz;
    gl_Position=vec4(clip,1.,1.);
}

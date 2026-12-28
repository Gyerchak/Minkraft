#version 450
layout(location=0) in vec3 p;
layout(location=1) in vec4 color;
layout(location=2) in uint info;
layout(location=0) out vec4 c;
layout(location=1) out vec3 tex;
void main(){
    c=color; tex=vec3(float(info&255)/255.,float((info>>8)&255)/255.,p.z);
    gl_Position=vec4(p.xy,0.,1.);
}

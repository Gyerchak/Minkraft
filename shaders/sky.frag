#version 450
#extension GL_GOOGLE_include_directive : require
#include "common.glsl"
layout(location=0) in vec3 ray;
layout(location=1) in vec2 clip;
layout(location=0) out vec4 outColor;
float hash(vec2 p){
    vec3 v=fract(p.xyx*vec3(.1031,.11369,.13787));
    v+=dot(v,v.yzx+19.19);
    return fract((v.x+v.y)*v.z);
}
float stars(vec2 p){
    return step(.993,hash(floor(p)))*step(.82,1.-length(fract(p)-.5));
}
void main(){
    if(pc.params.z<0.){
        vec2 d=(clip-pc.offset.xy)*vec2(pc.params.y,1.);
        float r=length(d);
        vec3 sky=mix(vec3(.032,.067,.108),vec3(.056,.136,.178),1.-clip.y*.5);
        sky+=vec3(.035,.127,.16)*exp(-r*r);
        sky+=vec3(.11,.41,.53)*exp(-abs(r-pc.offset.z)*26.);
        sky+=stars(gl_FragCoord.xy*.155)*.5;
        outColor=vec4(sky,1.);
        return;
    }
    if(pc.params.w<0.){outColor=vec4(.035,.25,.35,1.);return;}
    vec3 v=normalize(ray);
    float h=max(v.y,0.);
    float day=pc.sun.w;
    vec3 zenith=mix(vec3(.012,.024,.10),vec3(.14,.46,.79),day);
    vec3 sky=mix(horizon(),zenith,smoothstep(0.,.9,pow(h,.55)));
    float a=dot(v,pc.sun.xyz);
    if(day<1.)sky+=stars(v.xz/(h+.15)*155.)*(1.-day)*smoothstep(.03,.25,h);
    sky+=vec3(1.,.76,.39)*pow(max(a,0.),55.)*.38*day;
    if(a>.9986)sky=vec3(1.,.96,.79);
    if(a<-.999)sky=vec3(.83,.91,1.);
    if(h>.025&&pc.params.w>.5){
        vec2 p=floor(v.xz/(h+.001)*19.+vec2(pc.params.x*.16,0.));
        float n=hash(floor(p/7.))*.48+hash(floor(p/3.))*.32+hash(p)*.2;
        if(n>.62)sky=mix(sky,vec3(.92,.97,.99)*(.27+.77*day),smoothstep(.03,.28,h)*.82);
    }
    outColor=vec4(sky,1.);
}

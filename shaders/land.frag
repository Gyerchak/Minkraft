#version 450
#extension GL_GOOGLE_include_directive : require
#include "common.glsl"
layout(set=0,binding=0) uniform sampler2DArray tiles;
layout(set=0,binding=1,std140) uniform Lights {vec4 points[16];};
layout(location=0) in vec3 pos;
layout(location=1) in vec2 uv;
layout(location=2) flat in vec3 tint;
layout(location=3) flat in uint flags;
layout(location=0) out vec4 outColor;
const vec3 normals[6]=vec3[](vec3(1,0,0),vec3(-1,0,0),vec3(0,1,0),vec3(0,-1,0),vec3(0,0,1),vec3(0,0,-1));
void main(){
    uint tile=flags&255; uint face=(flags>>8)&7;
    if(tile==254){
        if(pc.extra.w<0.){
            outColor=vec4(tint*(face==2?1.:face<2?.85:.64),1.);
            return;
        }
        vec3 n=normalize(pos);
        float diffuse=clamp(dot(n,pc.sun.xyz)*.72+.43,.12,1.);
        float rim=pow(1.-clamp(dot(n,pc.extra.xyz),0.,1.),3.);
        outColor=vec4(tint*diffuse+vec3(.12,.42,.55)*rim,1);
        return;
    }
    vec3 n=normals[face];
    float d=length(pos);
    vec3 base=tint;
    if(tile<253)base*=texture(tiles,vec3(uv,tile)).rgb;
    if(pc.offset.w!=0.&&(tile==0||tile==8||tile==1)){
        if(pc.offset.w<0.)base*=tile==8?vec3(2.15,.82,.39):vec3(1.33,.89,.76);
        else { float snow=pc.offset.w*(tile==1?.3:.92);
        base=mix(base,texture(tiles,vec3(uv,9)).rgb,snow); }
    }
    if(tile==5){
        float t=pc.params.x*.32;
        float foam=texture(tiles,vec3(uv*.37+vec2(t*.28,t*.09),5)).b;
        float fresnel=pow(1.-clamp(abs(pos.y)/d,0.,1.),4.);
        base=mix(base*vec3(.76,1.12,1.19),vec3(.63,.89,.98),fresnel*.67);
        base+=.14*(foam-.5);
        // Long, stepped wavelets stay visible when the small pixel tile mipmaps out.
        vec2 st=floor(uv*vec2(1.,4.));
        float waves=sin(dot(st,vec2(2.,11.))*.19634954+t*1.6)+cos(dot(st,vec2(-3.,9.))*.19634954-t*1.1);
        waves*=1.-smoothstep(.6,3.,length(fwidth(uv)));
        float sparkle=smoothstep(1.54,1.97,waves)*smoothstep(.0,.32,abs(pos.y)/d);
        base+=vec3(.24,.29,.26)*sparkle+vec3(.018,.021,.022)*waves;
        base=mix(base,vec3(.60,.83,.94),max(0.,pc.offset.w)*.7);
    }
    float light=pc.sun.w;
    float cosine=max(dot(n,pc.sun.xyz),0.);
    vec3 ambient=mix(vec3(.155,.205,.35),vec3(.70,.79,.87),light)*(.87+.13*n.y);
    vec3 sunlight=vec3(1.,.86,.64)*cosine*.62*light;
    vec3 lit=base*(ambient+sunlight);
    if(tile==253)lit=base;
    if(points[0].w>0.&&d<48.)for(int i=0;i<16;++i){
        vec4 pt=points[i]; if(pt.w<=0.)break;
        vec3 l=pt.xyz-pos;
        float power=max(0.,1.-length(l)/pt.w);
        float facing=.4+.6*max(0.,dot(n,normalize(l)));
        lit+=base*vec3(1.65,.91,.38)*power*power*facing;
    }
    if(d<24.&&pc.extra.w>=-1.&&tile<253){
        vec3 q=abs(pos-pc.extra.xyz);
        if(all(lessThanEqual(q,vec3(.5004)))){
            vec2 e=abs(fract(uv)-.5);
            lit=mix(lit,vec3(1.,.94,.76),max(e.x,e.y)>.48?.70:.07);
            if(pc.extra.w>=0.){
                vec4 crack=textureLod(tiles,vec3(uv,13.+pc.extra.w),0.);
                lit=mix(lit,crack.rgb,crack.a);
            }
        }
    }
    float fog=smoothstep(.22,1.,d/pc.params.y);
    vec3 air=horizon();
    if(pc.params.w<0.){air=vec3(.035,.25,.35);fog=smoothstep(0.,24.,d);}
    outColor=vec4(mix(lit,air,fog),1.);
}

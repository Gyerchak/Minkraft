#version 450
layout(location=0) in vec4 c;
layout(location=1) in vec3 tex;
layout(location=0) out vec4 pixel;
layout(set=0,binding=0) uniform sampler2DArray tiles;
void main(){
    pixel=c;
    if(tex.z>=0.)pixel*=texture(tiles,tex);
}

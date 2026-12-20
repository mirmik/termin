// Integrate the low solar light through the chasm and the spray over the water.
// A lower resolution than the color pass is sufficient for the broad rays.
in vec2 uv;
out vec4 color;
uniform sampler2DShadow shadows;
uniform sampler2D sceneDepth;
float waterfallSpray(vec3 ray,float dist,vec4 source) {
    // Thin drifting veils around the ballistic trajectory of the water.
    vec2 xz=source.xz-vec2(0.,2.8*source.w);
    float depth=dot(xz-eye.xz,ray.xz)/max(.001,dot(ray.xz,ray.xz));
    vec3 center=eye+depth*ray;
    if(abs(center.x-source.x)>15. || depth-14.>dist) return 0.;
    float total=0.;
    float offset=hash(gl_FragCoord.xy);
    for(int i=0;i<24;i++) {
        float t=depth-11.+(float(i)+offset)*.91;
        vec3 p=eye+t*ray;
        float fall=sat(1.-p.y/source.y);
        vec2 pos=source.xz-vec2(.34*sin(p.y*.35-time),4.06*source.w*sqrt(fall));
        float r=length(p.xz-pos);
        float radius=.54+5.9*fall*fall;
        float density=exp(-sq(r/radius))*sq(fall)*smoothstep(.0,2.,p.y);
        float turbulence=noise3(p*vec3(.65,.61,.41)+vec3(-.32,1.06,0.)*time);
        total+=density*turbulence*smoothstep(-.4,.51,dist-t);
    }
    return total*smoothstep(-.14,.28,time-fillTime(source.xyz));
}

void main() {
    float z=texture(sceneDepth,uv).r*2.-1.;
    vec3 ray = skyRay(uv);
    float dist=2.*nearZ*farZ/(farZ+nearZ-z*(farZ-nearZ))/dot(basis[2],ray);
    float span=min(259.,dist);
    float stepLen=span/42.;
    float t=(.15+.7*hash(gl_FragCoord.xy))*stepLen;
    float rays=0.;
    float mist=0.;
    for(int i=0;i<42;i++) {
        vec3 p=eye+ray*t;
        vec3 sc=sunView(p)*.5+.5;
        float visible=texture(shadows,sc);
        float thick=exp(-max(0.,p.y)*.097);
        float field=noise3(p*vec3(.07,.37,.11)+vec3(time*.064,0.,0.));
        float low=thick*thick*thick;
        float hot = exp(-.1*length(p.xz-vec2(-37.,107.)))+exp(-.138*length(p.xz-vec2(46.,89.)));
        mist+=low*max(0.,field-.33)*(.016+.12*hot)*stepLen*smoothstep(29.,127.,t);
        rays+=visible*(.19+thick*(.48+.65*field))*stepLen*.0035;
        t+=stepLen;
    }
    float d=length(ray-sun);
    float phase=exp(-d*7.);
    vec3 air=vec3(1.,.51,.19)*rays*(.043+.81*phase);
    air+=mist*mix(vec3(.101,.229,.291),vec3(.64,.42,.21),phase);
    float spray=waterfallSpray(ray,dist,falls[0])+waterfallSpray(ray,dist,falls[1]);
    air+=spray*vec3(.054,.103,.124);
    vec3 dusk=ion*mist*.24;
    color=vec4(mix(dusk,air,daylight())*smoothstep(.72,4.,time),1.);
}

// Coordinates are in world metres. Keep the time of each wave independent
// of the view so that the secondary camera sees the same moving fronts.
uniform float time;
uniform vec2 size;
uniform vec3 eye;
uniform mat3 basis;
uniform float lens;
uniform vec2 jitter;
uniform float flip;
uniform vec2 trackStart;
uniform vec2 trackEnd;
uniform float bow;
uniform vec4 falls[2];
uniform sampler3D noiseVolume;
uniform sampler2D clouds;
const vec3 sun = normalize(vec3(-.165,.112,1.));
const vec3 lamp = vec3(1.,.668,.344);
const vec3 ion = vec3(.022,.72,1.);
const vec3 frost = vec3(.23,1.,1.);
const float nearZ = .45;
const float farZ = 680.;
const float pi = 3.14159265359;
const float tau = 6.28318530718;

float sat(float x) { return clamp(x,0.,1.); }
float sq(float x) { return x*x; }
float hash(vec2 p) {
    vec3 a = fract(p.xyx*vec3(.1031,.103,.0973));
    a += dot(a,a.yzx+33.33);
    return fract((a.x+a.y)*a.z);
}
float noise3(vec3 p) { return textureLod(noiseVolume,p/96.,0.).r; }
float fbm(vec3 p) {
    return .52*noise3(p)+.266*noise3(p*2.07)+.14*noise3(p*4.08)+.074*noise3(p*8.46);
}
vec3 skyRay(vec2 screen) {
    vec2 k = ((screen-.5)*size-jitter)/(size.x*lens);
    vec3 d = normalize(basis*vec3(k,1.));
    d.y *= flip;
    return d;
}
float depthNdc(float z) {
    return ((farZ+nearZ)*z-2.*nearZ*farZ)/(farZ-nearZ);
}
vec4 project(vec3 p) {
    vec3 v = ((p-eye)*vec3(1.,flip,1.))*basis;
    return vec4(v.xy*2.*lens*vec2(1.,size.x/size.y)+2.*v.z*jitter/size,depthNdc(v.z),v.z);
}
vec3 sunView(vec3 p) {
    vec3 q = p-vec3(0.,18.,145.);
    vec3 right = normalize(vec3(sun.z,0.,-sun.x));
    return vec3(dot(q,right)/186.,dot(q,cross(sun,right))/96.,-dot(q,sun)/420.);
}

vec2 railSpine(float s) {
    vec2 delta = trackEnd-trackStart;
    vec2 side = normalize(vec2(delta.y,-delta.x));
    return trackStart + s*delta + side*bow*sin(s*pi);
}

float birth(vec3 p) {
    vec3 q = p*vec3(.13,.21,.18);
    float spread = .89 + min(137.,abs(115.-p.z))*.008 + min(1.38,.006*abs(p.x)+.016*max(p.x,0.));
    float raw = spread + .048*max(p.y,0.);
    float slope = max(0.,raw-4.9);
    return min(4.9,raw) + 1.64*(1.-exp(-.59*slope))
           + (noise3(q*.35)-.5)*.24 + (noise3(q)-.5)*.13;
}
float fillTime(vec3 p) {
    vec3 q = p*.095;
    float wave = 7. + clamp((224.-p.z)*.021,0.,4.72) + p.x*.009 + max(0.,p.y)*.017;
    return wave + (noise3(q*.43)-.5)*.52 + (noise3(q)-.5)*.2 + (noise3(q*3.1)-.5)*.094;
}
float daylight() { return smoothstep(6.7,9.8,time); }

const float moonRadius=.078;
const vec3 orbit = normalize(vec3(-.114,.351,1.));

vec3 satellite(vec3 d) {
    // Crescent of a second world, seen through the clouds.
    const float radius = moonRadius;
    vec3 dir = d-orbit*dot(d,orbit);
    float impact = length(dir)/radius;
    float radial = sqrt(max(0.,1.-impact*impact));
    vec3 N = normalize(dir/radius - orbit*radial);
    vec3 key = normalize(vec3(.24,-.92,.72));
    float irradiance = pow(sat(dot(N,key)),.76);
    float band = noise3(N*5.)+.3*noise3(N*22.);
    float gas = .90+.097*sin(N.y*66.+2.*N.x+8.*band)+.23*band;
    vec3 tint = mix(vec3(.026,.117,.17),vec3(.247,.526,.62),irradiance)*gas;
    vec3 rim = vec3(.24,.57,.72)*exp(-abs(impact-1.)*47.)*(.011+irradiance);
    return rim + tint*irradiance*(1.-smoothstep(.995,1.01,impact));
}
vec3 daySky(vec3 d) {
    vec2 uv = d.xy/max(.03,d.z)/vec2(3.12,2.1)+.5;
    uv.x += .00041*(time-9.);
    vec4 cover=textureLod(clouds,uv,0.);
    return cover.rgb+satellite(d)*cover.a;
}
vec3 sky(vec3 d) {
    float progress = smoothstep(.04,4.,time);
    vec3 clear = daySky(d);
    float dist = length(d-normalize(vec3(-14.,.19,80.)-eye));
    vec3 dusk = vec3(.00005,.00021,.00062) + ion*(.002+.114*progress)*exp(-12.*dist);
    dusk += progress*clear*vec3(.0005,.047,.08)*(.55+.45*exp(-abs(d.y)*5.3));
    float glow = (1.33*exp(-135.*dist)+.0018/(.03+dist))*exp(-.65*max(0.,time-1.));
    dusk += ion*glow;
    vec2 c = d.xy/max(d.z,.1)*440.;
    float rnd = hash(floor(c));
    float star = max(0.,1.-length(fract(c)-.5)*3.2)*smoothstep(moonRadius,moonRadius+.001,length(d-orbit));
    dusk += vec3(.4,.82,1.)*sq(star)*step(.994,rnd)*(.26+.2*cos(time*2.+34.*rnd));
    // A widening aperture in the cloud deck follows the advancing light.
    float lit = smoothstep(6.47,8.48,time-1.85*dist);
    vec3 horizon = mix(dusk,clear,lit);
    float u = length(d-sun);
    horizon += lamp*lit*(12.*(1.-smoothstep(.0078,.0095,u))+.31*exp(-23.*u));
    return horizon;
}

vec3 air(vec3 rgb, vec3 point, vec3 ray, float dist, float solid) {
    float elevation = max(0.,point.y);
    float scatter = .00054+.0028*exp(-.086*elevation);
    float mist = .90+.16*(noise3(point*.043)-.5);
    float opacity = 1.-exp(-scatter*mist*max(0.,dist-23.));
    vec3 fog = mix(vec3(.027,.107,.166),vec3(.88,.464,.185),exp(-6.5*length(ray-sun)));
    fog += lamp*1.5*exp(-16.*length(ray-sun));
    vec3 deep = vec3(.0007,.009,.019) * (1.-.86*smoothstep(.0,.41,ray.y));
    deep += ion*.127*exp(-length(ray-vec3(-.115,.005,.99))*10.);
    fog = mix(deep,fog,daylight()*(.40+.6*solid));
    return mix(rgb,fog,opacity);
}

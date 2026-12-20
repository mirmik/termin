in vec2 uv;
out vec4 color;
uniform sampler2D picture;
uniform sampler2D haze;
uniform vec3 headlight;

vec3 spread(vec2 pos,float level) {
    vec2 w = exp2(level)*.62/size;
    return .25*(textureLod(picture,pos+w,level).rgb+textureLod(picture,pos-w,level).rgb+
               textureLod(picture,pos+vec2(w.x,-w.y),level).rgb+
               textureLod(picture,pos+vec2(-w.x,w.y),level).rgb);
}
uniform float weight;

void main() {
    vec3 rgb = textureLod(picture,uv,0.).rgb;
    float w = log2(size.x/1500.);
    vec3 glow = spread(uv,2.+w)*.29 + spread(uv,3.59+w)*.29
              + spread(uv,5.2+w)*.24 + spread(uv,7.17+w)*.18;
    float dark = 1.-daylight();
    vec4 projected = project(vec3(-14.,.12,80.));
    vec2 center = .5+.5*projected.xy/projected.w;
    vec2 off = (uv-center)*vec2(1.,size.y/size.x);
    float flare = exp(-275.*length(off)) + .154*exp(-42.*length(off));
    flare += exp(-abs(off.y)*1017.)*.65*exp(-abs(off.x)*18.);
    rgb += frost*flare*(2.83+2.1*sin(time*6.6))*exp(-time*1.24);
    rgb += texture(haze,uv).rgb;
    float track = smoothstep(9.,10.3,time)*(1.-smoothstep(15.,15.4,time));
    vec4 pos=project(headlight);
    vec2 h=(uv-(.5+.5*pos.xy/pos.w))*vec2(1.,size.y/size.x);
    float beam = exp(-222.*length(h))+.24*exp(-48.*length(h))+
                 .89*exp(-abs(h.y)*1917.-abs(h.x)*65.);
    rgb+=vec3(1.,.45,.117)*beam*track*1.86;
    rgb += max(glow-.01,0.)*(.093+dark*.56);
    vec2 xy = (uv-.5)*vec2(1.11,1.);
    rgb *= 1.06-.7*dot(xy,xy);
    color=vec4(rgb*weight,0.);
}

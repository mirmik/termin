in vec3 p;
in vec3 n;
in vec2 st;
flat in int kind;
flat in float key;
flat in float edge;
noperspective in vec3 bary;
uniform sampler2DShadow shadows;
out vec4 color;

const int ROCK=0, GLASS=1, PEARL=2, GOLD=3, DARK=4;
const int LIGHT=5, PINE=6, MOSS=7, FALL=8, RAIL=9, TRAIN=10;
uniform float trainProgress;
float sunVisibility(vec3 normal) {
    vec3 sc = sunView(p+normal*.072)*.5+.5;
    if(any(greaterThan(abs(sc-.5),vec3(.497)))) return .55;
    sc.z -= .00023;
    vec2 offset = .72/vec2(textureSize(shadows,0));
    return .25*(texture(shadows,sc+vec3(offset,0.))+
                texture(shadows,sc-vec3(offset,0.))+
                texture(shadows,sc+vec3(offset.x,-offset.y,0.))+
                texture(shadows,sc+vec3(-offset.x,offset.y,0.)));
}

vec3 surface(vec3 N, vec3 ray, float dist) {
    float rough = .65;
    vec3 glow = vec3(0.);
    vec3 base = vec3(.14,.19,.23);
    float metal = .01;
    float shadow = sunVisibility(N);
    float detail = 1.-smoothstep(80.,290.,dist);
    float noise = fbm(p*1.72);
    float wet = 1.-smoothstep(.0,.84,p.y);
    float panel = 1.;
    if(kind==ROCK || kind==MOSS) {
        vec3 q = p*vec3(1.,.51,1.3);
        float strata = fbm(q*.42);
        vec3 grain = vec3(noise3(q*1.72),noise,noise3(q*3.47))-.5;
        float bed = .5+.5*sin(p.y*5.36 - .82*p.x + 8.*noise3(p*.36)+2.*noise);
        float cracks = smoothstep(.009,.058,abs(.44-fbm(q*.85)));
        float grass = smoothstep(.49,.85,N.y+.75*(strata-.51)+.38*(noise-.46));
        if(kind==MOSS) grass = max(grass,.85);
        float cap = smoothstep(25.,57.,p.y+13.*strata)*smoothstep(.15,.83,N.y+noise-.5);
        if(p.x>-62. && p.z<135.) cap = 0.;
        vec3 basalt = mix(vec3(.018,.029,.041),vec3(.127,.153,.177),smoothstep(.29,.81,strata));
        basalt *= .64+.105*bed*detail+1.23*(noise-.5)+.19*cracks;
        base = mix(basalt,vec3(.034,.091,.052)*(.86+noise-.32),grass);
        base = mix(base,vec3(.47,.65,.79),cap);
        base *= 1.-.6*wet;
        N = normalize(N+grain*(.54+.51*detail));
        rough = .89-.52*wet;
    } else if (kind==PINE) {
        base = mix(vec3(.009,.036,.034),vec3(.096,.205,.117),key*.83+st.y*.17);
        base *= .58+.64*st.y + (noise-.5)*.8;
        glow = vec3(.237,.23,.069)*pow(max(0.,dot(ray,sun)),6.)*shadow*(.18+st.y);
        rough = .88;
    } else if (kind==FALL) {
        vec3 q = vec3(st.x*14.,st.y*14.-time*6.4,key*53.);
        q.y=st.y*43.-time*11.9;
        float foam = .32*noise3(q)+.18*noise3(q*2.7)+.5*noise3(q*vec3(4.,.051,.7));
        float stream = smoothstep(.32,.68,foam-.42*sq(st.x-.5));
        base = mix(vec3(.092,.205,.236),vec3(.65,.85,.96),stream);
        glow = vec3(.096,.168,.218)*(stream+.42);
        rough = .22;
    } else if (kind==LIGHT || kind==RAIL || kind==TRAIN) {
        base = vec3(.25,.46,.54);
        glow = mix(vec3(.066,1.78,2.77),vec3(4.7,2.17,.54),step(.58,key))*(.63+.77*key);
        if (kind==TRAIN) {
            float cars=fract(st.y*4.);
            float slit=abs(sin(tau*st.x)-.026);
            float stripe=1.-smoothstep(.392,.531,slit);
            float cap=smoothstep(.062,.178,st.y)*(1.-smoothstep(.88,.961,st.y));
            float windows=step(.16,fract(st.y*37.))*step(.086,cars)*step(cars,.905);
            float trim=1.-smoothstep(.01,.05,abs(slit-.621));
            base=mix(vec3(.39,.62,.778),vec3(.002,.021,.058),stripe);
            glow=vec3(.052,.93,1.44)*trim+vec3(1.13,.492,.136)*stripe*windows*cap;
            glow+=lamp*(.004/(.00083+sq(st.y)));
            glow+=vec3(.83,.061,.013)*exp(-sq((1.-st.y)*41.));
            metal=.42;
        }
        rough = .18;
    } else if (kind==GLASS) {
        vec2 window = vec2(58.*st.x,1.8*p.y+key);
        vec2 local = fract(window)-.5;
        vec2 scale = max(fwidth(window),.001);
        float gap = min((.414-abs(local.y))/scale.y,(.389-abs(local.x))/scale.x);
        float pane = smoothstep(-.5,.5,gap);
        float lights = hash(floor(window)+key*10.);
        glow = smoothstep(.76,.958,lights)*pane*mix(vec3(.008,.26,.38),vec3(1.06,.53,.127),key);
        base = mix(vec3(.032,.067,.093),vec3(.009,.085,.118),pane);
        metal = .43;
        rough = .122+.18*(1.-pane);
    } else {
        vec2 tile = vec2((p.x+p.z)*2.1, p.y*1.24);
        float pit = .5-abs(fract(tile.y+key)-.5);
        float scale = fwidth(tile.y);
        panel = 1.-.38*(1.-smoothstep(.008,.04,pit))*sat(1.-scale);
        panel -= .087*hash(floor(tile)+key*23.);
        if(kind==PEARL) {
            base = mix(vec3(.48,.57,.63),vec3(.93,.88,.76),key);
            metal=.38;
            rough=.264;
        } else if(kind==GOLD) {
            base = vec3(.97,.36,.078);
            metal=.79;
            rough=.203;
        } else {
            base = vec3(.036,.073,.098);
            metal=.5;
            rough=.34;
        }
        base *= panel;
    }

    vec3 reflected = reflect(ray,N);
    float ndv = max(.001,dot(N,-ray));
    float ndl = max(.0,dot(N,sun));
    vec3 H = normalize(sun-ray);
    float ndh = sat(dot(N,H));
    float alpha = rough*rough;
    float lobe = sq(alpha)/(pi*sq(1.+sq(ndh)*(sq(alpha)-1.)));
    vec3 f0 = mix(vec3(.036),base,metal);
    vec3 fresnel = mix(f0,vec3(1.),pow(1.-ndv,5.));
    float geom = mix(ndl,1.,alpha*.5)*mix(ndv,1.,alpha*.5);
    vec3 spec = min(vec3(16.),lobe*fresnel*ndl/max(.012,4.*geom));
    vec3 skylight = mix(vec3(.008,.025,.048),vec3(.157,.34,.57),sat(.52+.48*N.y));
    vec3 ambient = base*skylight*(1.-metal*.65);
    vec3 sunlit = (base*(1.-metal*.53)*ndl+spec)*vec3(3.32,1.92,.703)*shadow;
    vec3 skyTint = mix(vec3(.009,.063,.099),vec3(.24,.5,.68),smoothstep(-.32,.37,reflected.y));
    skyTint = mix(skyTint,vec3(1.2,.89,.6),exp(-3.3*length(reflected-sun)));
    float rim = sq(1.-ndv)*shadow;
    vec3 bounce = fresnel*skyTint*(1.-rough*.71) + rim*vec3(.069,.129,.15);
    float ao = .37+.63*smoothstep(.0,7.,p.y);
    float side = max(0.,dot(N,normalize(vec3(-.84,.27,-.11))));
    vec3 reflectedSun = vec3(.79,.359,.127) * side*side*base*.93;
    reflectedSun *= mix(.21,1.,smoothstep(.51,16.,p.y));
    ambient+=reflectedSun;
    if(kind==PEARL || kind==GOLD || kind==DARK) {
        float specular=sat(dot(reflect(ray,N),normalize(vec3(-.71,.13,-.55))));
        float sweep=pow(specular,79.)*smoothstep(.2,8.,p.y);
        sunlit+=sweep*vec3(1.38,.67,.24);
        float wash=exp(-abs(p.y-17.15)*.71)*(1.-smoothstep(60.,153.,p.z));
        glow+=max(0.,-N.y)*vec3(.014,.181,.227)*wash;
    }
    return (ambient+bounce)*ao+sunlit+glow;
}

void main() {
    vec3 view = p-eye;
    vec3 ray = normalize(view);
    float dist = length(view);
    float born = time-birth(p);
    if(kind==FALL) {
        float height=mix(falls[0].y,falls[1].y,step(0.,p.x));
        born=time-birth(vec3(p.x,height,p.z))-st.y*.82;
    }
    if(p.y<-.01 || born<0.) discard;
    if (kind==TRAIN && trainProgress<.147*st.y) discard;
    if (kind==FALL && noise3(vec3(st.x*38.,st.y*3.7-time*3.,key*31.))<.17+.79*sq(st.x-.5)+.258*st.y*st.y) discard;
    vec3 N = normalize(n);
    if(dot(N,ray)>0.) N = -N;
    vec3 width = max(fwidth(bary),vec3(.000001));
    vec3 pixels = bary/width;
    bool natural = kind==ROCK || kind==MOSS || kind==PINE;
    float lineDist = min(pixels.y,pixels.z);
    if(natural) lineDist = min(lineDist,pixels.x);
    float radius = size.x/1750.;
    float thin = sat(1./(max(width.x,max(width.y,width.z))*radius*4.8));
    float stroke = (1.-smoothstep(.0,.58+radius*.303,lineDist)) * (.048+.952*thin);
    float grazing = sq(1.-abs(dot(N,ray)));
    float change = time-fillTime(p);
    float solid = smoothstep(-.07,.15,change);
    float level = (.136+.47*noise3(p*.21)+.34*grazing);
    float power = edge*level*(natural?.31:1.27);
    if(kind==PINE) power*=1.51;
    if(kind==FALL) power*=.66;
    float distanceFade = .13+.87*(1.-smoothstep(125.,313.,dist));
    float front = exp(-born*13.);
    float pulse = exp(-sq((born-.28)*23.));
    float trace = exp(-sq(change*12.));
    float dots = pow(max(0.,1.-min(1.,(pixels.x+pixels.y+pixels.z-max(max(pixels.x,pixels.y),pixels.z))/(2.2*radius))),3.);
    vec3 wire = vec3(.00006,.00064,.00158)+ion*(.0016+.019*grazing)*(.42+.7*key);
    wire += ion*power*(1.+.17*sin(time*3.-p.y*.35))*(stroke+.88*dots)*distanceFade;
    wire += (ion*.45+frost*(.21+2.48*stroke))*(front+.17*pulse)*(.53+.47*level);
    // A final pulse circles the newly closed transit ring, then travels
    // down the finished span as its materials arrive.
    float ring = length(vec2((p.x-54.)/.95,p.y-29.));
    float arc=atan((p.x-54.)/.95,p.y-29.);
    float scan=exp(-sq((time-5.73-abs(arc)*.26)*13.));
    float band=1.-smoothstep(1.34,2.38,abs(ring-12.65));
    if(p.z>96. && p.z<112.) wire+=frost*band*scan*(.31+1.6*stroke);
    vec3 full = surface(N,ray,dist);
    vec3 rgb = mix(wire,full,solid);
    rgb += mix(ion,lamp,solid)*trace*(.154+1.91*stroke+2.3*dots);
    color = vec4(air(rgb,p,ray,dist,solid),1.);
}

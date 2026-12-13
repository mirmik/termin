(() => {
  const box = document.getElementById("quay");
  if (!box || typeof terminGangway === "undefined") return;
  const find = css => box.querySelector(css);
  const map = find("canvas"), ctx = map.getContext("2d");
  if (!ctx) return;
  const width = find("#quay-width");
  const values = {cell: 100, side: 0, zoom: 0};
  for (const w of new Set(terminGangway.map(row => row.width))) {
    width.add(new Option(w ? w + " мм" : "Нет сходней", String(w)));
  }
  width.value = "800";

  function plan(row, result) {
    const w = map.clientWidth, h = map.clientHeight;
    if (!w || !h) return;
    const dpr = Math.min(3, devicePixelRatio || 1);
    map.width = Math.round(w * dpr);
    map.height = Math.round(h * dpr);
    ctx.scale(map.width / w, map.height / h);
    const zoom = values.zoom;
    const center = zoom === 0 ? 0 : (result.hit ? result.stop[0] : -1.1);
    const scale = zoom === 0 ? Math.min(w/13, h/6.7) : zoom === 1 ? w/2.5 : w/0.049;
    const x = t => w/2 + (t - center)*scale;
    const y = t => h/2 - t*scale;
    const unit = Math.min(1, w/630);
    const paper = "#efcf96", land = "#36797b", edge = "#bee9e0";
    const route = "#aef7a9", fire = "#ff8e5a", ink = "#0e2e39";

    function line(points, stroke, weight, fill, close=false, dash=[]) {
      ctx.beginPath();
      for (const [px,py] of points) ctx.lineTo(px,py);
      if (close) ctx.closePath();
      if (fill) {ctx.fillStyle = fill; ctx.fill();}
      if (stroke) {
        ctx.setLineDash(dash);
        ctx.lineWidth = weight;
        ctx.strokeStyle = stroke;
        ctx.stroke();
        ctx.setLineDash([]);
      }
    }
    function circle(px, py, size, fill, stroke) {
      ctx.beginPath();
      ctx.arc(px, py, size, 0, 2*Math.PI);
      ctx.fillStyle = fill;
      ctx.fill();
      if (stroke) {ctx.strokeStyle=stroke;ctx.lineWidth=1.5;ctx.stroke();}
    }
    const plot = ([a,b]) => [x(a),y(b)];
    ctx.fillStyle = "#1c4d64";
    ctx.fillRect(0,0,w,h);
    if (!zoom) {
      for (let i=1; i<=80; i++) {
        const a = i * 217 % w, b = 13 + (i*i * 21) % h;
        line([[a-6,b],[a,b-2],[a+6,b],[a+12,b-2],[a+18,b]],"#39728a",1);
      }
    }
    function deck(x0,x1,y0,y1) {
      ctx.fillStyle=paper;
      ctx.fillRect(x(x0),y(y1),(x1-x0)*scale,(y1-y0)*scale);
      for (let k=x0+.16;k<x1;k+=.16)
        line([[x(k),y(y0)],[x(k),y(y1)]],"#dbb880",1);
    }
    deck(-6,-1,-3,3);
    deck(1,6,-3,3);
    if (row.width) deck(-1,1,-row.width/2000,row.width/2000);

    // Every edge and corner below comes directly from surface_snapshot().
    for (const poly of row.polygons) {
      const points=poly.v.map(plot);
      line(points,null,0,land,true);
      points.forEach((start,i) => {
        const end=points[(i+1)%points.length];
        line([start,end],poly.edges.includes(i) ? "#6db1ae" : edge,
             poly.edges.includes(i) ? 1 : 1.65);
      });
    }
    if (zoom) {
      for (const poly of row.polygons)
        for (const [px,py] of poly.v.map(plot)) circle(px,py,3,edge,ink);
    }
    const a=plot(result.path[0]), b=plot([4,result.offset/1000]);
    const trace=result.path.map(plot), tip=plot(result.stop);
    const weight=Math.max(2.4,4*unit);
    line(trace,ink,weight+2.6);
    line(trace,route,weight);
    line([a,tip],fire,weight,null,false,[7,5]);
    if (result.hit) {
      const [u,v]=tip, r=5*unit+1;
      circle(u,v,r+2,ink);
      for (const d of [-r,r]) line([[u-d,v-r],[u+d,v+r]],fire,2.4);
    }
    if (result.partial) circle(...trace[trace.length-1],4,route,ink);
    if (!zoom) {
      for (const [i,[u,v]] of [a,b].entries()) {
        circle(u,v,Math.max(4,6*unit),i ? "white" : route,ink);
        ctx.fillStyle="white";
        ctx.font="bold "+Math.max(12,16*unit)+"px sans-serif";
        ctx.textAlign="center";
        ctx.fillText(i ? "Б" : "А",u,v-12);
      }
    }
    const size=[1,.25,.005][zoom] * scale;
    const label=["1 м","25 см","5 мм"][zoom];
    ctx.fillStyle=ink;
    ctx.fillRect(7,h-31,size+63,24);
    line([[15,h-16],[15,h-20],[15,h-18],[15+size,h-18],[15+size,h-20],[15+size,h-16]],"white",1.3);
    ctx.fillStyle="white";
    ctx.textAlign="left";
    ctx.font="12px sans-serif";
    ctx.fillText(label,22+size,h-15);
  }

  const fixed = n => n.toFixed(3).replace(".",",").replace("-","−");
  function paint() {
    const row=terminGangway.find(p=>p.width===Number(width.value)&&p.cell===values.cell);
    const result=row.runs.find(p=>p.offset===values.side);
    for(const key of Object.keys(values))
      for(const b of box.querySelectorAll("[data-"+key+"]"))
        b.setAttribute("aria-pressed", String(Number(b.dataset[key])===values[key]));
    find("#quay-floor").textContent=result.floor===null ? "Нет попадания" : "Доска в " + result.floor + " м";
    find("#quay-path").textContent=(result.partial ? "До края" : "До Б") +
      " · " + result.path.length + " точки";
    find("#quay-ray").textContent=result.hit ? "Край при X = "+fixed(result.stop[0])+" м" : "Свободно до Б";
    find(".quay-info").textContent="Полигоны под лучом · "+result.visited.join(" → ");
    map.setAttribute("aria-label","План двух пристаней. " +
       (result.partial ? "Путь обрывается на левой." : "Маршрут доходит до правой.") +
       (result.hit ? " Прямая пересекает границу сетки." : " Прямая свободна."));
    plan(row,result);
  }
  for(const key of Object.keys(values))
    for(const b of box.querySelectorAll("[data-"+key+"]"))
      b.addEventListener("click", () => {values[key]=Number(b.dataset[key]);paint();});
  width.addEventListener("change",paint);
  find(".quay-back").addEventListener("click",()=>{
    width.value="800";
    Object.assign(values,{cell:100,side:0,zoom:0});
    paint();
  });
  box.hidden=false;
  paint();
  new ResizeObserver(paint).observe(map);
})();

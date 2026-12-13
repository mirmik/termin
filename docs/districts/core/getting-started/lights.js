(() => {
  const box = document.getElementById("termin-light-pan")
  if (!box) return
  const get = name => box.querySelector("#tp-" + name)
  const canvas = get("sea"), slider = get("move")
  const ctx = canvas.getContext("2d")
  if (!ctx) return
  ctx.setTransform(2, 0, 0, 2, 0, 0)
  ctx.lineJoin = "round"
  ctx.lineCap = "round"
  const marks = [
    {id: "buoy", depth: 5, height: 1, color: "#ff7347"},
    {id: "boat", depth: 10, height: 4, color: "#8dfbea"},
    {id: "beacon", depth: 20, height: 12, color: "#fff1a7"}
  ]
  let ortho = false, focus = 10, eyeX = 0

  // In this view the camera looks along +Y. The image is 800 by 400 in both modes.
  const scale = y => ortho ? 20 : 200 / y
  const screen = (x, y, z) => [400 + (x - eyeX) * scale(y), 200 + (4 - z) * scale(y)]
  const path = points => {
    ctx.beginPath()
    for (const [x, y] of points) ctx.lineTo(x, y)
  }
  const shape = (color, points) => {
    path(points)
    ctx.closePath()
    ctx.fillStyle = color
    ctx.fill()
  }
  const line = (color, width, ...points) => {
    path(points)
    ctx.strokeStyle = color
    ctx.lineWidth = width
    ctx.stroke()
  }
  const polygon = (color, points) => shape(color, points.map(p => screen(...p)))
  const face = (color, depth, ...points) => polygon(color, points.map(([x, z]) => [x, depth, z]))
  const wire = (color, width, ...points) => line(color, width, ...points.map(p => screen(...p)))
  const disk = (x, y, r, color) => {
    ctx.beginPath()
    ctx.arc(x, y, r, 0, Math.PI * 2)
    ctx.fillStyle = color
    ctx.fill()
  }
  const wash = (a, b, colors) => {
    const gradient = ctx.createLinearGradient(0, a, 0, b)
    colors.forEach(([at, color]) => gradient.addColorStop(at, color))
    ctx.fillStyle = gradient
    ctx.fillRect(0, a, 800, b - a)
  }
  const halo = (x, y, r, color) => {
    const grad = ctx.createRadialGradient(x, y, 0, x, y, r)
    grad.addColorStop(0, color)
    grad.addColorStop(1, color.slice(0, 7) + "00")
    disk(x, y, r, grad)
  }

  function background() {
    let seed = 1342
    const random = () => (seed = (1664525 * seed + 1013904223) >>> 0) / 4294967296
    const horizon = ortho ? 280 : 200
    wash(0, horizon, [[0,"#253d69"],[.45,"#776986"],[.75,"#d38982"],[1,"#ffcf91"]])
    for (let i=0; i<85; ++i) disk(random()*800, random()*horizon*.54, random()*.85+.25, "#fff5db99")
    const sun = horizon * .71
    halo(166, sun, 89, "#ffe9a057")
    disk(166, sun, 23, "#ffecbe")
    for (let i=0; i<26; ++i) {
      const x = random()*900-110, y = horizon*(.52+random()*.42), len = 17 + random()*130
      shape(i%3 ? "#ffd1b24d" : "#593b6461", [[x,y],[x+len*.35,y-2],[x+len*.84,y-2.8],[x+len,y],[x+len*.24,y+1]])
    }
    for (let i=0; i<3; ++i) {
      const hills = [[-20,horizon+1]]
      for (let x=-20;x<=820;x+=20) {
        const base = (1 + Math.cos(x*.020+i*1.91)) * (16-i*4) + random()*(10-i*2)
        hills.push([x, horizon - base - (2-i)*6])
      }
      hills.push([820,horizon+1])
      shape(["#7d617e","#584f71","#3a4865"][i],hills)
    }
    wash(horizon, 400, [[0,"#ca8d7e"],[.12,"#587c91"],[.56,"#21516c"],[1,"#112f48"]])
    for (let i=0;i<320;++i) {
      const f=random(), y=horizon+(400-horizon)*f, x=random()*800, len=3+random()*(11+23*f)
      line(i%4 ? "#aacbcd44" : "#091d3068",.5+f*.85,[x,y],[x+len,y])
    }
    for (let i=0;i<54;++i) {
      const f=random(), x=166+(random()-.5)*(45+135*f), y=horizon+(400-horizon)*f
      line(f<.28?"#ffd397b0":"#efac7c70",.6+f,[x,y],[x+4+random()*19,y])
    }
  }

  function lantern(mark) {
    const [x,y]=screen(0,mark.depth,mark.height)
    const r=Math.max(3,Math.min(6,scale(mark.depth)*.23))
    halo(x,y,r*5.3,mark.color+"88")
    disk(x,y,r+1.5,mark.color)
    disk(x,y,r*.68,"#fff9d6")
  }
  function tower() {
    const ink="#202d47", d=20
    face("#27374e",d,[-12,0],[-10,.38],[-9,.95],[-6,1.05],[-4,1.47],[-1,1.64],[1,1.65],[3,1.32],[8,.96],[11,0])
    face("#61535b",d,[-8,.94],[-6,1.35],[-2,1.92],[2,1.82],[6,1.35],[8,.85],[4,1.03],[-2,1.46])
    face("#f4bd8d",d,[2.32,1.33],[2.32,3.55],[4,4.35],[5.65,3.55],[5.65,1.12])
    face("#935452",d,[2.02,3.33],[3.92,4.68],[5.98,3.33],[5.6,3.33],[3.92,4.3],[2.35,3.33])
    face("#23354d",d,[5.6,1.1],[5.6,3.38],[7.2,3.03],[7.2,1.02])
    face(ink,d,[3.46,1.34],[3.46,2.77],[4.32,2.77],[4.32,1.31])
    for(const x of [2.77,4.77,6.14]) face("#ffdd8d",d,[x,2.1],[x,2.76],[x+.43,2.76],[x+.43,2.1])
    // Project the tapered tower a section at a time, keeping a sunlit and a shaded face.
    const width=z=>1.51-.065*z
    for(const [a,b,base,shade] of [[1.52,4.4,"#ffe5bf","#ae9aa2"],[4.4,6.1,"#d95642","#913947"],
                                   [6.1,8.6,"#ffebc5","#ae9aa2"],[8.6,10.05,"#d95642","#913947"],
                                   [10.05,11.02,"#ffebc5","#ae9aa2"]]){
      face(base,d,[-width(a),a],[width(a),a],[width(b),b],[-width(b),b])
      face(shade,d,[width(a)*.18,a],[width(a),a],[width(b),b],[width(b)*.18,b])
    }
    for(const z of [2.48,6.85,9.18]) face(ink,d,[-.39,z],[-.39,z+.66],[-.11,z+.66],[-.11,z])
    face(ink,d,[-1.42,10.9],[-1.42,11.2],[1.42,11.2],[1.42,10.9])
    face(ink,d,[-.85,11.2],[-.85,12.76],[.85,12.76],[.85,11.2])
    face("#f4af5c",d,[-.62,11.45],[-.62,12.52],[.62,12.52],[.62,11.45])
    face("#482c44",d,[-1.18,12.66],[0,13.47],[1.18,12.66])
    wire(ink,1,[0,d,13.4],[0,d,13.82])
    for(const x of [-1.34,-.88,.88,1.34]) wire(ink,1,[x,d,11.15],[x,d,11.67])
    wire(ink,1,[-1.34,d,11.67],[1.34,d,11.67])
    lantern(marks[2])
  }

  function boat() {
    const ink="#122739"
    wire(ink,1.9,[0,10,2.9],[0,10,4.42])
    wire(ink,1.1,[-3.4,10,1.4],[0,10,4.27],[3.4,10,1.7])
    face("#c5cad0",10,[-1.45,1.08],[-1.45,2.72],[.93,2.72],[1.76,1.08])
    face("#213d50",10,[-1.27,1.76],[-1.27,2.48],[-.38,2.48],[-.38,1.76])
    face("#244558",10,[-.18,1.76],[-.18,2.48],[.82,2.48],[1.22,1.76])
    face("#f4bc6d",10,[-1.72,2.68],[-1.5,2.97],[1.18,2.97],[1.27,2.68])
    wire("#e0c3a2",1.3,[1.32,10,1.97],[3.41,10,2.06],[4,10,2.23])
    for(const x of [1.73,2.4,3.1,3.8]) wire("#d7c1aa",1.2,[x,10,1.15],[x,10,2.04])
    face("#ea9b56",10,[-4.3,1.52],[-2.6,1.44],[1.92,1.44],[4.38,1.82],[4.08,1.45],[-4.24,1.18])
    face("#14314b",10,[-4.24,1.26],[-1,1.14],[1.98,1.18],[4.25,1.57],[3.11,.02],[-3.62,.02])
    face("#b94843",10,[-3.81,.35],[3.39,.43],[3.11,0],[-3.62,0])
    for(const x of [-2.7,-1.7,.3,1.2,2.26])disk(...screen(x,10,.79),2.65,"#ffc989")
    wire("#88adb0",1.5,[-4.65,10,0],[3.92,10,0])
    lantern(marks[1])
  }
  function buoy() {
    const d=5
    face("#112c43",d,[-.52,0],[-.65,.21],[-.23,.33],[.22,.33],[.64,.21],[.5,0])
    face("#ec553d",d,[-.59,.13],[-.66,.25],[-.25,.4],[.23,.4],[.65,.25],[.6,.15])
    face("#ffd6aa",d,[-.15,.38],[-.08,.82],[.08,.82],[.15,.38])
    wire("#22273e",2,[-.25,d,.32],[-.12,d,1.03],[.12,d,1.03],[.25,d,.32])
    wire("#aacacc",1.45,[-.86,d,0],[-.4,d,0],[-.3,d,.03],[.48,d,0],[.91,d,0])
    lantern(marks[0])
  }
  const number = x => (+x.toFixed(3)).toString().replace(".", ",").replace("-", "−")
  const signed = x => (x > 0 ? "+" : "") + number(x)
  const modes = box.querySelectorAll("[data-proj]")
  const planes = box.querySelectorAll("[data-depth]")
  function paint() {
    const dx = +slider.value
    eyeX = -dx / scale(focus)
    background()
    tower()
    boat()
    buoy()
    const active = marks.find(m => m.depth === focus)
    const [x,y] = screen(0,focus,active.height)
    ctx.setLineDash([5,6])
    line("#fff1c995",1.3,[400,0],[400,400])
    if (dx) line("#fff1c9",1.6,[400,y],[x,y])
    ctx.setLineDash([])
    const radius=14
    ctx.beginPath()
    ctx.arc(x,y,radius,0,Math.PI*2)
    ctx.strokeStyle="#fff6d8"
    ctx.lineWidth=1.6
    ctx.stroke()
    for(const sign of [-1,1]) {
      line("#fff2da",1.8,[x+sign*11,y],[x+sign*19,y])
      line("#fff2da",1.8,[x,y+sign*11],[x,y+sign*19])
    }
    const labels = []
    for(const m of marks) {
      const [u,v] = screen(0,m.depth,m.height)
      const field = get(m.id)
      field.textContent=signed(u-400) + " px"
      field.dataset.u=u
      field.dataset.v=v
      labels.push(field.parentNode.textContent.trim().replace(/\s+/g," "))
    }
    get("delta").textContent=signed(dx) + " px"
    get("shift").textContent="Сдвиг камеры по X  " + signed(eyeX) + " м"
    canvas.dataset.eye=eyeX
    canvas.setAttribute("aria-label","Три огня. Сдвиги от середины кадра. " + labels.join(". "))
    for(const b of modes) b.setAttribute("aria-pressed", String((b.dataset.proj === "o") === ortho))
    for(const b of planes) b.setAttribute("aria-pressed", String(+b.dataset.depth === focus))
  }
  for(const b of modes) b.onclick=()=>{ortho=b.dataset.proj==="o"; paint()}
  for(const b of planes) b.onclick=()=>{focus=+b.dataset.depth; paint()}
  get("zero").onclick=()=>{slider.value=0; paint()}
  get("reset").onclick=()=>{slider.value=60; ortho=false; focus=10; paint()}
  slider.oninput=paint
  let drag=null
  canvas.onpointerdown=e=>{
    if(e.button!==0 || !e.isPrimary || drag) return
    canvas.setPointerCapture(e.pointerId)
    drag = {id:e.pointerId,x:e.clientX,initial:+slider.value}
  }
  canvas.onpointermove=e=>{
    if (!drag || drag.id!==e.pointerId) return
    const width=canvas.getBoundingClientRect().width
    slider.value=Math.round(drag.initial+(e.clientX-drag.x)*800/width)
    paint()
  }
  canvas.onlostpointercapture=()=>{drag=null}
  box.hidden=false
  paint()
})()

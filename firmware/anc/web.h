#pragma once
// Web control page served by the ESP32 ("ANC Console"). Polls /api/status twice a second.
// Self-contained: no external fonts or scripts, so it works on a hotspot with no internet.
const char PAGE_HTML[] PROGMEM = R"HTML(
<!doctype html>
<html lang="en">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>ANC Console</title>
<style>
:root{
  --bg:#070b12;--card:#0f1521;--card2:#131b2a;--line:#1f2a3d;--txt:#e6edf7;--mut:#7d8aa3;
  --ref:#38bdf8;--err:#f59e0b;--good:#34d399;--bad:#f43f5e;--acc:#a78bfa;
}
*{box-sizing:border-box}
html,body{margin:0;background:var(--bg);color:var(--txt);
  font:15px/1.4 system-ui,-apple-system,"Segoe UI",Roboto,sans-serif}
body{background:radial-gradient(1200px 600px at 10% -10%,#132036 0%,transparent 60%),
  radial-gradient(900px 500px at 110% 10%,#1c1433 0%,transparent 55%),var(--bg);min-height:100vh}
.wrap{max-width:980px;margin:0 auto;padding:18px 16px 40px}
header{display:flex;align-items:center;gap:12px;margin-bottom:16px}
.logo{width:38px;height:38px;border-radius:11px;display:grid;place-items:center;
  background:linear-gradient(135deg,#22d3ee,#a78bfa);box-shadow:0 6px 24px #22d3ee33}
.logo svg{width:24px;height:24px}
h1{font-size:18px;margin:0;letter-spacing:.3px}
.sub{color:var(--mut);font-size:12.5px}
.sp{flex:1}
.pill{white-space:nowrap;padding:6px 12px;border-radius:999px;font-size:12px;font-weight:700;letter-spacing:.8px;
  border:1px solid var(--line);background:var(--card);display:flex;align-items:center;gap:7px}
.dot{width:8px;height:8px;border-radius:50%;background:var(--mut)}
.pill.on{border-color:#34d39955;color:var(--good)} .pill.on .dot{background:var(--good);box-shadow:0 0 10px var(--good)}
.pill.cal{border-color:#a78bfa55;color:var(--acc)} .pill.cal .dot{background:var(--acc);animation:blink .6s infinite alternate}
.pill.off .dot{background:#64748b}
.link{font-size:12px;color:var(--mut);display:flex;align-items:center;gap:6px}
.link .dot{width:7px;height:7px}
.link.ok .dot{background:var(--good)} .link.bad .dot{background:var(--bad)}
@keyframes blink{to{opacity:.25}}
.grid{display:grid;gap:14px;grid-template-columns:minmax(0,1.05fr) minmax(0,1fr)}
@media(max-width:760px){.grid{grid-template-columns:minmax(0,1fr)}.sub{display:none}}
.card{background:linear-gradient(180deg,var(--card2),var(--card));border:1px solid var(--line);
  border-radius:18px;padding:16px 18px;box-shadow:0 10px 30px #0006}
.card h2{margin:0 0 10px;font-size:12px;font-weight:700;color:var(--mut);letter-spacing:1.2px;text-transform:uppercase}
.gauge{position:relative;display:grid;place-items:center;margin-top:-4px}
.gauge svg{width:100%;max-width:340px}
.gval{position:absolute;bottom:22px;text-align:center}
.gval b{font-size:46px;font-weight:800;font-variant-numeric:tabular-nums;letter-spacing:-1px}
.gval span{display:block;color:var(--mut);font-size:12px;margin-top:-4px}
.note{color:var(--mut);font-size:12px;text-align:center;margin-top:4px}
.meter{margin:12px 0 16px}
.mrow{display:flex;justify-content:space-between;align-items:baseline;margin-bottom:6px}
.mrow .n{font-weight:600}
.mrow .v{font-variant-numeric:tabular-nums;font-weight:700;font-size:20px}
.mrow .v small{font-size:11px;color:var(--mut);font-weight:500;margin-left:3px}
.bar{position:relative;height:12px;border-radius:7px;background:#0a0f19;border:1px solid var(--line);overflow:hidden}
.fill{position:absolute;inset:0 auto 0 0;width:0;border-radius:7px;transition:width .35s ease}
.peak{position:absolute;top:-1px;bottom:-1px;width:3px;border-radius:2px;background:#fff;opacity:.85;transition:left .35s}
.ticks{display:flex;justify-content:space-between;color:#4b5873;font-size:10px;margin-top:4px;font-variant-numeric:tabular-nums}
.ref .fill{background:linear-gradient(90deg,#0c4a6e,var(--ref))}
.err .fill{background:linear-gradient(90deg,#78350f,var(--err))}
.ref .v{color:var(--ref)} .err .v{color:var(--err)}
.ctrl{display:grid;grid-template-columns:1fr 1fr;gap:10px}
.toggle{grid-column:1/-1;display:flex;align-items:center;justify-content:space-between;
  padding:14px 16px;border-radius:14px;background:#0a0f19;border:1px solid var(--line);cursor:pointer;user-select:none}
.toggle .t{font-weight:700;font-size:16px}
.toggle .d{color:var(--mut);font-size:12px}
.sw{width:62px;height:34px;border-radius:999px;background:#253047;position:relative;transition:.25s}
.sw::after{content:"";position:absolute;top:4px;left:4px;width:26px;height:26px;border-radius:50%;
  background:#cbd5e1;transition:.25s;box-shadow:0 2px 6px #0008}
.toggle.on .sw{background:linear-gradient(90deg,#059669,var(--good));box-shadow:0 0 18px #34d39955}
.toggle.on .sw::after{left:32px;background:#fff}
.toggle.dis{opacity:.5;pointer-events:none}
button,.btn{appearance:none;border:1px solid var(--line);background:#0a0f19;color:var(--txt);
  border-radius:12px;padding:12px;font:600 14px system-ui,sans-serif;cursor:pointer;position:relative;overflow:hidden;
  text-decoration:none;text-align:center;display:flex;align-items:center;justify-content:center;gap:8px}
button:hover,.btn:hover{border-color:#334261;background:#0d1422}
button:active,.btn:active{transform:translateY(1px)}
button:disabled{opacity:.5;cursor:default}
.cal .prog{position:absolute;left:0;bottom:0;height:3px;width:0;background:var(--acc)}
.slider{grid-column:1/-1;padding:12px 14px;border-radius:12px;background:#0a0f19;border:1px solid var(--line)}
.slider .mrow .v{font-size:16px;color:var(--acc)}
input[type=range]{width:100%;accent-color:var(--acc);margin:6px 0 0}
.seg{display:flex;gap:8px;margin-top:8px;flex-wrap:wrap}.seg button{padding:10px 14px}.seg button.on{border-color:var(--acc);color:var(--acc)}.seg input{width:96px;padding:10px;border-radius:12px;border:1px solid var(--line);background:#0a0f19;color:var(--txt);font:600 15px system-ui,sans-serif}
.chart{grid-column:1/-1}
#ch{width:100%;height:210px;display:block}
.legend{display:flex;gap:14px;font-size:12px;color:var(--mut);margin-top:6px;flex-wrap:wrap}
.legend i{display:inline-block;width:10px;height:10px;border-radius:3px;margin-right:6px;vertical-align:-1px}
.toast{position:fixed;left:50%;bottom:22px;transform:translateX(-50%) translateY(30px);opacity:0;
  background:#1b2436;border:1px solid #2b3956;padding:10px 16px;border-radius:12px;font-size:13px;transition:.3s;pointer-events:none}
.toast.show{opacity:1;transform:translateX(-50%) translateY(0)}
footer{color:#4b5873;font-size:11.5px;text-align:center;margin-top:18px}
</style>
</head>
<body>
<div class="wrap">
<header>
  <div class="logo"><svg viewBox="0 0 24 24" fill="none" stroke="#06101c" stroke-width="2.4" stroke-linecap="round">
    <path d="M2 12h2l2-6 3 12 3-9 2 6 2-3h6"/></svg></div>
  <div><h1>ANC Console</h1><div class="sub">FxLMS active noise control · ESP32-S3</div></div>
  <div class="sp"></div>
  <div class="link bad" id="link"><span class="dot"></span><span id="linkt">connecting</span></div>
  <div class="pill off" id="mode"><span class="dot"></span><span id="modet">—</span></div>
</header>

<div class="grid">
  <section class="card">
    <h2>Noise reduction</h2>
    <div class="gauge">
      <svg viewBox="0 0 300 175">
        <defs><linearGradient id="gg" x1="0" x2="1">
          <stop offset="0" stop-color="#f43f5e"/><stop offset=".3" stop-color="#f59e0b"/><stop offset=".6" stop-color="#34d399"/><stop offset="1" stop-color="#22d3ee"/></linearGradient></defs>
        <path d="M30 160 A120 120 0 0 1 270 160" stroke="#1a2335" stroke-width="18" fill="none" stroke-linecap="round"/>
        <path id="arc" d="M30 160 A120 120 0 0 1 270 160" stroke="url(#gg)" stroke-width="18" fill="none" stroke-linecap="round"
              pathLength="100" stroke-dasharray="0 100" style="transition:stroke-dasharray .5s"/>
        <g id="tk" fill="#4b5873" font-size="10" text-anchor="middle"></g>
        <circle id="knob" cx="30" cy="160" r="11" fill="#e6edf7" stroke="#070b12" stroke-width="4" style="transition:cx .5s,cy .5s;filter:drop-shadow(0 0 6px #fff8)"/>
      </svg>
      <div class="gval"><b id="red">0.0</b><span>dB quieter</span></div>
    </div>
    <div class="note" id="rnote">Turn ANC off for a few seconds to set the baseline.</div>
  </section>

  <section class="card">
    <h2>Microphones</h2>
    <div class="meter ref">
      <div class="mrow"><span class="n">Reference</span><span class="v"><span id="refv">—</span><small>dBFS</small></span></div>
      <div class="bar"><div class="fill" id="reff"></div><div class="peak" id="refp"></div></div>
    </div>
    <div class="meter err">
      <div class="mrow"><span class="n">Error</span><span class="v"><span id="errv">—</span><small>dBFS</small></span></div>
      <div class="bar"><div class="fill" id="errf"></div><div class="peak" id="errp"></div></div>
      <div class="ticks"><span>-90</span><span>-70</span><span>-50</span><span>-30</span><span>-10</span><span>0</span></div>
    </div>
  </section>

  <section class="card">
    <h2>Control</h2>
    <div class="ctrl">
      <div class="toggle" id="anc"><div><div class="t" id="anct">ANC is off</div><div class="d">Tap to switch</div></div><div class="sw"></div></div>
      <div class="slider" id="modebox">
        <div class="mrow"><span class="n">Mode</span><span class="v" id="modev">Tone 200 Hz</span></div>
        <div class="seg">
          <button id="mTone">Tone</button><button id="mBroad">Broadband</button>
          <input id="hz" type="number" min="50" max="1000" step="1" value="200" aria-label="Tone frequency in Hz">
          <button id="hzSet">Set Hz + Tune</button><button id="mH2" title="Also cancel 2 x frequency (speaker distortion)">2&times;</button>
        </div>
        <div class="ticks"><span id="tnote">Tone: set Hz with the phone silent (1 s tune), then play the tone</span></div>
      </div>
      <button class="cal" id="cal"><span>&#9673;</span><span id="calt">Calibrate (8 s)</span><span class="prog" id="calp"></span></button>
      <button id="rst"><span>&#8634;</span>Reset weights</button>
      <div class="slider">
        <div class="mrow"><span class="n">Step size &mu;</span><span class="v" id="muv">0.010</span></div>
        <input id="mu" type="range" min="0.001" max="0.1" step="0.001" value="0.01">
        <div class="ticks"><span>slow, stable</span><span>fast, may squeal</span></div>
      </div>
      <a class="btn" style="grid-column:1/-1" href="/api/capture" id="cap">&#8681; Download 1 s capture (CSV)</a>
    </div>
  </section>

  <section class="card">
    <h2>History · last 2 min</h2>
    <canvas id="ch"></canvas>
    <div class="legend"><span><i style="background:var(--good)"></i>Reduction (dB)</span>
      <span><i style="background:var(--err)"></i>Error level</span>
      <span><i style="background:#34d39922;border:1px solid #34d39966"></i>ANC on</span></div>
  </section>
</div>
<footer>Calibrate in a quiet room after moving the speaker or mics · Serial: c a r w</footer>
</div>
<div class="toast" id="toast"></div>

<script>
const $=id=>document.getElementById(id);
const N=240, hist=[];
let mode='idle', pend=0, lastOk=0, pk={ref:-120,err:-120}, muTimer, calT0=0;

function toast(m){const t=$('toast');t.textContent=m;t.classList.add('show');clearTimeout(t._h);t._h=setTimeout(()=>t.classList.remove('show'),1800);}
async function hit(u,msg){try{const r=await fetch(u);if(msg)toast(msg);return r;}catch(e){toast('Board not reachable');}}

// gauge ticks: -10..30 dB
const GMIN=-10,GMAX=30;
(function(){let s='';for(let v=GMIN;v<=GMAX;v+=10){const a=Math.PI*(1-(v-GMIN)/(GMAX-GMIN));
  s+=`<text x="${150+98*Math.cos(a)}" y="${163-98*Math.sin(a)}">${v}</text>`;}$('tk').innerHTML=s;})();
function gauge(v){const f=Math.max(0,Math.min(1,(v-GMIN)/(GMAX-GMIN)));
  $('arc').setAttribute('stroke-dasharray',`${f*100} 100`);
  const a=Math.PI*(1-f);$('knob').setAttribute('cx',150+120*Math.cos(a));$('knob').setAttribute('cy',160-120*Math.sin(a));
  const r=$('red');r.textContent=(v>0?'+':'')+v.toFixed(1);
  r.style.color=v<0?'var(--bad)':v<6?'var(--err)':'var(--good)';}

function meter(k,db){const p=x=>Math.max(0,Math.min(100,(x+90)/90*100));
  $(k+'v').textContent=db<=-119?'—':db.toFixed(1);
  $(k+'f').style.width=p(db)+'%';
  pk[k]=Math.max(db,pk[k]-1.5);$(k+'p').style.left=`calc(${p(pk[k])}% - 2px)`;}

function setMode(m){mode=m;const el=$('mode'),t=$('modet'),a=$('anc');
  el.className='pill '+(m==='anc'?'on':(m==='calibrating'||m==='tuning')?'cal':'off');
  t.textContent=m==='anc'?'ANC ON':m==='calibrating'?'CALIBRATING':m==='tuning'?'TUNING':'ANC OFF';
  if(!pend){a.classList.toggle('on',m==='anc');$('anct').textContent=m==='anc'?'ANC is on':'ANC is off';}
  a.classList.toggle('dis',m==='calibrating'||m==='tuning');
  $('cal').disabled=m==='calibrating';
  $('rnote').textContent=m==='anc'?'Compared with the last ANC-off level.':
    m==='calibrating'?'Learning the speaker → error mic path. Keep quiet.':'Turn ANC on to start cancelling.';}

function draw(){const c=$('ch'),d=devicePixelRatio||1,W=c.clientWidth,H=c.clientHeight;
  if(c.width!==W*d){c.width=W*d;c.height=H*d;}const g=c.getContext('2d');g.setTransform(d,0,0,d,0,0);g.clearRect(0,0,W,H);
  const L=30,R=W-6,T=8,B=H-18,X=i=>L+(R-L)*i/(N-1),Y=v=>B-(B-T)*(Math.max(-10,Math.min(30,v))+10)/40,
        Ye=v=>B-(B-T)*(Math.max(-90,Math.min(0,v))+90)/90;
  const off=N-hist.length;
  g.fillStyle='#34d3991a';hist.forEach((h,i)=>{if(h.m==='anc')g.fillRect(X(i+off)-1,T,(R-L)/(N-1)+2,B-T);});
  g.strokeStyle='#1c2638';g.fillStyle='#4b5873';g.font='10px system-ui';g.lineWidth=1;
  for(let v=-10;v<=30;v+=10){g.beginPath();g.moveTo(L,Y(v));g.lineTo(R,Y(v));g.stroke();g.fillText(v,4,Y(v)+3);}
  g.fillText('−2 min',L,H-4);g.fillText('now',R-20,H-4);
  if(hist.length<2)return;
  g.strokeStyle='#f59e0b88';g.lineWidth=1.2;g.beginPath();hist.forEach((h,i)=>{const x=X(i+off),y=Ye(h.e);i?g.lineTo(x,y):g.moveTo(x,y)});g.stroke();
  const gr=g.createLinearGradient(0,T,0,B);gr.addColorStop(0,'#34d39955');gr.addColorStop(1,'#34d39900');
  g.beginPath();hist.forEach((h,i)=>{const x=X(i+off),y=Y(h.r);i?g.lineTo(x,y):g.moveTo(x,y)});
  g.strokeStyle='#34d399';g.lineWidth=2.2;g.stroke();g.lineTo(X(N-1),Y(0));g.lineTo(X(off),Y(0));g.fillStyle=gr;g.fill();}

async function tick(){try{const s=await (await fetch('/api/status',{cache:'no-store'})).json();
  lastOk=Date.now();meter('ref',s.refDb);meter('err',s.errDb);gauge(s.redDb);setMode(s.mode);
  if(!muTimer&&document.activeElement!==$('mu')){$('mu').value=s.mu;$('muv').textContent=(+s.mu).toFixed(3);}
  if(s.trip&&!window._trip){window._trip=1;toast('Safety stop: ANC switched off (it got louder). Recalibrate or lower mu.');}
  if(!s.trip)window._trip=0;
  if(s.tone!==undefined){$('modev').textContent=s.tone?('Tone '+Math.round(s.hz)+' Hz'):'Broadband';$('mTone').classList.toggle('on',!!s.tone);$('mBroad').classList.toggle('on',!s.tone);if(document.activeElement!==$('hz')&&s.tone&&!(window._hzEdit&&Date.now()-window._hzEdit<20000))$('hz').value=Math.round(s.hz);}
  if(s.tres!==undefined){const n=$('tnote');
    if(s.mode==='tuning')n.textContent='Tuning… keep quiet';
    else if(s.tres===1&&s.tuned)n.textContent='Tuned at '+Math.round(s.hz)+' Hz (phase fix '+Math.round(s.tdiff)+'°)'+(s.t2ok?' + '+Math.round(2*s.hz)+' Hz':'')+'. Play the tone, then ANC on.';
    else if(s.tres===-1)n.textContent='Tune failed: too noisy. Stop the phone tone and press Set Hz + Tune again.';
    else if(s.tres===-3)n.textContent='Tune failed: error mic clipping. Turn the amp knob down a little and tune again.';
    else if(s.tres===-2)n.textContent='Tune failed: speaker too quiet. Check the amp knob.';
    else n.textContent='Not tuned at this frequency: press Set Hz + Tune (phone silent).';
    if(window._tw&&s.mode!=='tuning'&&Date.now()-window._tw>1500){window._tw=0;toast(s.tres===1?'Tuned ✓':'Tune failed — see note');}}
  if(s.h2!==undefined)$('mH2').classList.toggle('on',!!s.h2);
  hist.push({r:s.redDb,e:s.errDb,m:s.mode});if(hist.length>N)hist.shift();draw();
}catch(e){}
  const ok=Date.now()-lastOk<2500;$('link').className='link '+(ok?'ok':'bad');$('linkt').textContent=ok?'live':'offline';}

$('anc').onclick=()=>{const on=mode!=='anc';pend=1;$('anc').classList.toggle('on',on);
  $('anct').textContent=on?'ANC is on':'ANC is off';hit('/api/set?anc='+(on?1:0),on?'ANC on':'ANC off').then(()=>setTimeout(()=>pend=0,700));};
$('cal').onclick=()=>{hit('/api/cal','Calibrating… keep the room quiet');calT0=Date.now();
  const p=$('calp');p.style.transition='none';p.style.width='0';requestAnimationFrame(()=>{p.style.transition='width 8s linear';p.style.width='100%';});
  setTimeout(()=>{p.style.transition='opacity .4s';p.style.opacity=0;setTimeout(()=>{p.style.width=0;p.style.opacity=1;},400)},6100);};
$('rst').onclick=()=>hit('/api/reset','Weights reset');
$('mTone').onclick=()=>hit('/api/set?tone=1&hz='+$('hz').value,'Tone mode '+$('hz').value+' Hz');
$('mH2').onclick=()=>{const on=!$('mH2').classList.contains('on');hit('/api/set?harm='+(on?1:0),on?'2nd harmonic canceller on':'2nd harmonic canceller off');};
$('mBroad').onclick=()=>hit('/api/set?tone=0','Broadband mode');
$('hz').oninput=()=>{window._hzEdit=Date.now();};
$('hzSet').onclick=async()=>{window._hzEdit=Date.now();const v=$('hz').value;await hit('/api/set?tone=1&anc=0');await hit('/api/tune?hz='+v,'Tuning at '+v+' Hz… keep quiet 2 s');window._tw=Date.now();};
$('mu').oninput=e=>{$('muv').textContent=(+e.target.value).toFixed(3);clearTimeout(muTimer);
  muTimer=setTimeout(()=>{hit('/api/set?mu='+e.target.value);muTimer=0;},150);};
$('cap').onclick=()=>toast('Recording 1 s…');
addEventListener('resize',draw);
setInterval(tick,500);tick();draw();
</script>
</body>
</html>
)HTML";

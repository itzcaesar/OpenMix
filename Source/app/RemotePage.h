#pragma once

// The phone / browser remote page served by RemoteServer at "/". Self-contained (no network
// fetches): it talks to /api/state, /api/command and /ws on the same host.
//
// Direction: docs/DESIGN.md (ENERGY 2 / RHYTHM 1 / MOTION 1). Same theme tokens as Theme.h,
// following the phone's light/dark setting; every channel ends in its coloured name plate like
// the desktop columns; colour only for state (amber on, red mute/rec/clip, yellow solo, green level).
// Thumb-first layout: transport at the top, section tabs at the bottom, 44 px touch targets.
// Contrast pairs are the ones measured for Theme.h (text 4.5:1+, control edges 3:1+).

static const char* const kRemotePageHtml = R"HTML(<!doctype html>
<html lang="en"><head><meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1,viewport-fit=cover">
<meta name="color-scheme" content="dark light">
<meta name="theme-color" content="#232327" media="(prefers-color-scheme: dark)">
<meta name="theme-color" content="#cfcfd2" media="(prefers-color-scheme: light)">
<meta name="apple-mobile-web-app-capable" content="yes">
<title>OpenMix remote</title>
<style>
:root{--win:#232327;--panel:#2b2b30;--well:#1d1d21;--meter:#101013;--raised:#3a3a41;--line:#3d3d44;--edge:#787884;--text:#ececf0;--dim:#b9b9c2;--amber:#f0a23b;--onamber:#1a1a1a;--amberedge:#f0a23b;--mute:#d9383e;--solo:#f5c518;--level:#43d13d;--clip:#e5484d;--focus:#ececf0;--mono:ui-monospace,"JetBrains Mono",Consolas,monospace;--r:5px;--rc:7px}
@media (prefers-color-scheme:light){:root{--win:#cfcfd2;--panel:#dedee0;--well:#c4c4c8;--raised:#efeff1;--line:#b9b9be;--edge:#6d6d76;--text:#1c1c20;--dim:#45454c;--amberedge:#1c1c20;--focus:#1c1c20}}
*{box-sizing:border-box;-webkit-tap-highlight-color:transparent}
html{-webkit-text-size-adjust:100%}
body{margin:0;background:var(--win);color:var(--text);font:15px/1.4 system-ui,-apple-system,"Segoe UI",Roboto,sans-serif;padding-bottom:calc(72px + env(safe-area-inset-bottom))}
button,select,input{font:inherit;color:inherit}
button{min-height:44px;padding:0 10px;font-size:14px;font-weight:600;background:var(--raised);border:1px solid var(--edge);border-radius:var(--r);cursor:pointer;touch-action:manipulation;user-select:none}
@media (hover:hover){button:hover{border-color:var(--text)}}
button:active{background:var(--well)}
button:disabled{opacity:.5;cursor:not-allowed}
button.on{background:var(--amber);color:var(--onamber);border-color:var(--amberedge)}
button.mute.on,button.rec.on{background:var(--mute);color:#fff;border-color:var(--mute)}
button.solo.on{background:var(--solo);color:#1a1a1a;border-color:var(--amberedge)}
:focus-visible{outline:2px solid var(--focus);outline-offset:2px}
select{min-height:44px;padding:0 10px;background:var(--raised);border:1px solid var(--edge);border-radius:var(--r);cursor:pointer;font-size:14px}
label{cursor:pointer}
.mono{font-family:var(--mono);font-variant-numeric:tabular-nums}

/* Header: name, connection, and the transport keys you reach for mid-stream */
header{position:sticky;top:0;z-index:20;background:var(--win);border-bottom:1px solid var(--line);padding:calc(8px + env(safe-area-inset-top)) 12px 10px}
.bar{display:flex;align-items:center;gap:10px;margin-bottom:8px}
h1{margin:0;font-size:17px;font-weight:700;flex:1}
.conn{display:flex;align-items:center;gap:6px;margin:0;font-size:13px;color:var(--dim)}
.dot{width:9px;height:9px;border-radius:50%;background:var(--amber)}
.conn.ok .dot{background:var(--level)}
.conn.bad .dot{background:var(--mute)}
.cpu{font-size:13px;color:var(--dim)}
.transport{display:grid;grid-template-columns:repeat(3,1fr);gap:6px}#btnMarker{grid-column:1/-1}
@media (min-width:480px){.transport{grid-template-columns:repeat(6,1fr)}}
.banner{margin:10px 12px 0;padding:10px 12px;border:1px solid var(--mute);border-radius:var(--rc);background:var(--panel);font-size:14px}
.banner b{display:block;margin-bottom:2px}
main{padding:4px 12px 12px;max-width:1080px;margin:0 auto}
.view[hidden]{display:none}
h2{margin:16px 0 8px;font-size:12px;font-weight:700;letter-spacing:.06em;text-transform:uppercase;color:var(--dim);display:flex;justify-content:space-between}
.note{color:var(--dim);font-size:14px;margin:12px 0}
.cols{display:grid;gap:4px}
@media (min-width:740px){.cols{grid-template-columns:1fr 1fr;gap:16px;align-items:start}}

/* Channel: readout, meter, fader, keys, then the coloured name plate (the desk's motif) */
.ch{background:var(--panel);border:1px solid var(--line);border-radius:var(--rc);overflow:hidden;margin-bottom:10px}
.chb{padding:10px 12px 12px}
.row{display:flex;align-items:center;gap:8px}
.row .grow{flex:1}
.nudge{width:44px;padding:0;font-family:var(--mono);font-size:18px}
.db{min-width:84px;padding:0 6px;background:var(--well);border-color:var(--line);font-family:var(--mono);font-variant-numeric:tabular-nums;font-weight:500;font-size:14px}
.lbl{font-size:13px;color:var(--dim);min-width:40px}
.meter{position:relative;height:8px;margin:10px 0 2px;background:var(--meter);border-radius:2px;overflow:hidden}
.meter i{position:absolute;left:0;top:0;bottom:0;width:0}
.meter .zones{width:100%;background:linear-gradient(90deg,#43d13d 0 75%,#f0a23b 88%,#e5484d 100%)}
.meter .cover{left:auto;right:0;width:100%;background:var(--meter)}
.meter .clip{left:auto;right:0;width:6px}
.meter .clip.hot{background:var(--clip)}
input[type=range]{-webkit-appearance:none;appearance:none;width:100%;height:44px;margin:0;background:transparent;cursor:pointer;touch-action:pan-y}
input[type=range]::-webkit-slider-runnable-track{height:6px;background:var(--well);border:1px solid var(--edge);border-radius:3px}
input[type=range]::-moz-range-track{height:6px;background:var(--well);border:1px solid var(--edge);border-radius:3px}
input[type=range]::-webkit-slider-thumb{-webkit-appearance:none;width:22px;height:36px;margin-top:-16px;border:1px solid var(--edge);border-radius:4px;background:linear-gradient(var(--raised) 0 44%,var(--text) 44% 56%,var(--raised) 56%)}
input[type=range]::-moz-range-thumb{width:22px;height:36px;border:1px solid var(--edge);border-radius:4px;background:linear-gradient(var(--raised) 0 44%,var(--text) 44% 56%,var(--raised) 56%)}
.keys{display:flex;flex-wrap:wrap;gap:6px;margin-top:6px}
.keys button{flex:1 0 calc(20% - 5px);min-width:0;padding:0 4px}
.fx{margin-top:10px;padding-top:10px;border-top:1px solid var(--line)}
.fx[hidden]{display:none}
.plate{display:flex;align-items:center;justify-content:space-between;gap:8px;min-height:36px;padding:6px 12px;font-weight:650;font-size:15px}
.plate span{overflow:hidden;text-overflow:ellipsis;white-space:nowrap}
.plate small{font:600 12px var(--mono);letter-spacing:.04em}

/* Sends & voice pad */
.field{display:flex;flex-direction:column;gap:4px;margin:8px 0}
.field span{font-size:13px;color:var(--dim)}
.panel{background:var(--panel);border:1px solid var(--line);border-radius:var(--rc);padding:12px;margin-bottom:10px}
.send{display:grid;grid-template-columns:minmax(96px,32%) 1fr auto;align-items:center;gap:8px}
.send button:first-child{padding:0 6px;overflow:hidden;text-overflow:ellipsis;white-space:nowrap}
.modes{display:grid;grid-template-columns:repeat(5,1fr);gap:6px;margin-bottom:10px}
.modes button{padding:0 2px;font-size:13px}
.used::after{content:"";display:inline-block;width:6px;height:6px;margin-left:4px;border-radius:50%;background:currentColor;vertical-align:middle}
.xy{position:relative;width:100%;max-width:360px;aspect-ratio:1;margin:0 auto;background:var(--well);border:1px solid var(--edge);border-radius:var(--rc);touch-action:none;overflow:hidden;cursor:crosshair}
.xy::before,.xy::after{content:"";position:absolute;background:var(--line);pointer-events:none}
.xy::before{left:50%;top:0;bottom:0;width:1px}
.xy::after{top:50%;left:0;right:0;height:1px}
.ring{position:absolute;inset:12%;border:1px dashed var(--edge);border-radius:50%;pointer-events:none}
.ring[hidden]{display:none}
.xl{position:absolute;font-size:11px;font-weight:700;letter-spacing:.04em;color:var(--dim);pointer-events:none}
.tl{top:8px;left:10px}.tc{top:8px;left:50%;transform:translateX(-50%)}.tr{top:8px;right:10px}
.bl{bottom:8px;left:10px}.bc{bottom:8px;left:50%;transform:translateX(-50%)}.br{bottom:8px;right:10px}
.puck{position:absolute;width:26px;height:26px;border-radius:50%;background:var(--amber);border:2px solid var(--onamber);transform:translate(-50%,-50%);pointer-events:none}
.reads{display:grid;grid-template-columns:1fr 1fr;gap:8px;margin-top:10px}
.reads div{background:var(--well);border-radius:var(--r);padding:6px 10px}
.reads b{display:block;font-size:11px;letter-spacing:.04em;color:var(--dim)}
.snaps{display:grid;grid-template-columns:repeat(6,1fr);gap:6px;margin-top:10px}
.snaps button{padding:0 2px}

/* Soundboard & scenes */
.pages{display:flex;gap:6px}
.pages button{width:44px;padding:0}
.pads{display:grid;grid-template-columns:repeat(2,1fr);gap:8px}
@media (min-width:640px){.pads{grid-template-columns:repeat(5,1fr)}}
.pad{position:relative;min-height:76px;padding:8px 8px 12px;display:flex;flex-direction:column;align-items:center;justify-content:center;gap:2px;overflow:hidden;word-break:break-word}
.pad small{font:500 11px var(--mono);color:var(--dim)}
.pad.on small{color:var(--onamber)}
.pad.empty{color:var(--dim);font-weight:500}
.pad .bar{position:absolute;left:0;right:0;bottom:0;height:4px}
.pad.on .bar,.pad.empty .bar{display:none}
.prog{position:absolute;left:0;bottom:0;height:4px;width:0;background:var(--onamber)}
.scenes{display:grid;gap:8px}
@media (min-width:520px){.scenes{grid-template-columns:1fr 1fr}}
.scenes button{justify-content:space-between;display:flex;align-items:center;text-align:left;min-height:52px;padding:0 14px}
.mdtitle{font:600 16px/1.25 var(--sans);white-space:nowrap;overflow:hidden;text-overflow:ellipsis}
.mdsub{font:400 13px/1.2 var(--sans);color:var(--dim);margin:2px 0 8px}
.mdhdr{display:flex;align-items:center;gap:10px;margin-bottom:8px}
.mdart{width:46px;height:46px;border-radius:6px;object-fit:cover;background:var(--well);border:1px solid var(--edge);flex:none}
.mdart[hidden]{display:none}
.mdmeta{min-width:0;flex:1}
.mdmeta .mdsub{margin:2px 0 0}
.mdsecs{display:flex;flex-wrap:wrap;gap:6px;margin-top:8px}
.mdsecs button{min-height:34px;padding:0 10px;font-size:12px;border-left:3px solid var(--amber)}
.mdtracks{display:grid;gap:6px;max-height:46vh;overflow-y:auto;margin-top:8px}
.mdtr{display:flex;justify-content:space-between;align-items:center;gap:10px;width:100%;text-align:left;min-height:44px;padding:0 12px}
.mdtr span{overflow:hidden;text-overflow:ellipsis;white-space:nowrap}
.mdtr small{font:500 12px var(--mono);color:var(--dim);flex:none}
.mdtr.on small{color:inherit}

/* Section tabs sit under the thumb */
footer{position:fixed;left:0;right:0;bottom:0;z-index:20;background:var(--win);border-top:1px solid var(--line);padding:6px 8px calc(6px + env(safe-area-inset-bottom))}
footer nav{display:grid;grid-template-columns:repeat(5,1fr);gap:6px;max-width:640px;margin:0 auto}
footer button{min-height:48px;padding:0 4px;font-size:13px;background:transparent;border-color:transparent;color:var(--dim)}
footer button[aria-current=page]{background:var(--panel);border-color:var(--edge);color:var(--text)}

.dialog{position:fixed;inset:0;z-index:50;display:flex;align-items:center;justify-content:center;padding:20px;background:#000000b3}
.dialog[hidden]{display:none}
.dialog form{width:100%;max-width:340px;background:var(--panel);border:1px solid var(--edge);border-radius:10px;padding:18px}
.dialog h2{margin:0 0 6px;font-size:17px;letter-spacing:0;text-transform:none;color:var(--text)}
.dialog p{margin:0 0 12px;color:var(--dim);font-size:14px}
.dialog input{width:100%;min-height:48px;margin:4px 0 12px;padding:0 12px;font:500 20px var(--mono);letter-spacing:.2em;text-align:center;background:var(--well);border:1px solid var(--edge);border-radius:var(--r)}
.dialog button{width:100%}
@media (prefers-reduced-motion:reduce){*{transition:none!important;animation:none!important}}
</style></head>
<body>
<header>
  <div class="bar">
    <h1>OpenMix</h1>
    <span id="cpu" class="cpu mono" hidden></span>
    <p id="conn" class="conn" role="status"><span class="dot" aria-hidden="true"></span><span id="status">Connecting</span></p>
  </div>
  <div class="transport" role="group" aria-label="Monitor and recording">
    <button id="btnTalk" aria-pressed="false">Talkback</button>
    <button id="btnDim" aria-pressed="false">Dim</button>
    <button id="btnMono" aria-pressed="false">Mono</button>
    <button id="btnAlt" aria-pressed="false">Alt spk</button>
    <button id="btnRec" class="rec" aria-pressed="false">Record</button>
    <button id="btnReplay">Save replay</button>
    <button id="btnMarker" hidden>Add marker</button>
  </div>
</header>
<div id="banner" class="banner" role="alert" hidden><b>Can't reach OpenMix</b>Check that the PC is on, Phone remote is enabled in Settings, and this phone is on the same network. Retrying every 2 seconds.</div>
<main id="main">
  <p id="loading" class="note">Connecting to OpenMix on this network...</p>
  <section id="view-mix" class="view" aria-labelledby="t-mix" hidden>
    <div class="cols">
      <div><h2><span>Inputs</span><span id="inCount" class="mono"></span></h2><div id="strips"></div><p id="noStrips" class="note" hidden>No input channels on the desk yet. Add one in OpenMix.</p></div>
      <div><h2><span>Outputs</span><span id="outCount" class="mono"></span></h2><div id="buses"></div></div>
    </div>
  </section>
  <section id="view-pad" class="view" aria-labelledby="t-pad" hidden>
    <label class="field"><span>Channel</span><select id="target"></select></label>
    <div id="sendsBox" class="panel" hidden><h2 style="margin-top:0">Bus sends</h2><div id="sends"></div></div>
    <p id="padOff" class="panel" hidden>The voice pad is switched off on this channel.</p>
    <div id="padBox" class="panel">
      <h2 style="margin-top:0">Voice pad</h2>
      <div class="modes" role="group" aria-label="Pad mode">
        <button id="m0">Voice</button><button id="m1">Pan</button><button id="m2">Color</button><button id="m3">Space</button><button id="m4">3D 7.1</button>
      </div>
      <div id="xy" class="xy" tabindex="0" role="slider" aria-label="Voice pad position. Arrow keys move, Home resets." aria-valuemin="-100" aria-valuemax="100" aria-valuenow="0" aria-valuetext="">
        <div id="ring" class="ring" hidden></div>
        <span id="lTL" class="xl tl"></span><span id="lTC" class="xl tc"></span><span id="lTR" class="xl tr"></span>
        <span id="lBL" class="xl bl"></span><span id="lBC" class="xl bc"></span><span id="lBR" class="xl br"></span>
        <div id="puck" class="puck" style="left:50%;top:100%"></div>
      </div>
      <div class="reads"><div><b id="rA">X</b><span id="vA" class="mono">Flat</span></div><div><b id="rB">Y</b><span id="vB" class="mono">0%</span></div></div>
      <div class="snaps" role="group" aria-label="Snapshots">
        <button id="sn0" aria-label="Snapshot 1">S1</button><button id="sn1" aria-label="Snapshot 2">S2</button><button id="sn2" aria-label="Snapshot 3">S3</button><button id="sn3" aria-label="Snapshot 4">S4</button>
        <button id="armSave" aria-pressed="false">Save</button><button id="armClear" aria-pressed="false">Clear</button>
      </div>
      <div class="row" style="margin-top:10px">
        <label class="row grow"><span class="lbl">Glide</span>
          <select id="glide"><option value="0">Instant</option><option value="0.25">0.25 s</option><option value="0.5" selected>0.5 s</option><option value="1">1 s</option><option value="2">2 s</option><option value="4">4 s</option></select>
        </label>
        <button id="padReset">Reset pad</button>
      </div>
    </div>
  </section>
  <section id="view-sb" class="view" aria-labelledby="t-sb" hidden>
    <div class="panel">
      <div class="row"><label for="sbVol" class="lbl">Volume</label><input id="sbVol" class="grow" type="range" min="-60" max="12" step="0.5" value="0"><button id="sbVolDb" class="db" aria-label="Soundboard volume, tap for 0 dB">0.0 dB</button></div>
      <div class="row" style="justify-content:space-between;margin-top:6px">
        <div class="pages" role="group" aria-label="Pad page"><button id="pg0" class="on" aria-pressed="true">A</button><button id="pg1" aria-pressed="false">B</button><button id="pg2" aria-pressed="false">C</button><button id="pg3" aria-pressed="false">D</button></div>
        <button id="sbStop" class="mute on">Stop all</button>
      </div>
    </div>
    <div id="pads" class="pads"></div>
  </section>
  <section id="view-sc" class="view" aria-labelledby="t-sc" hidden>
    <h2>Scenes</h2>
    <div id="scenes" class="scenes"></div>
  </section>
  <section id="view-md" class="view" aria-labelledby="t-md" hidden>
    <div class="panel">
      <div class="mdhdr">
        <img id="mdArt" class="mdart" alt="" hidden>
        <div class="mdmeta"><div id="mdTitle" class="mdtitle">No media loaded</div><div id="mdSub" class="mdsub">Select a track below</div></div>
      </div>
      <div class="row"><span id="mdPos" class="mono">0:00</span><input id="mdScrub" class="grow" type="range" min="0" max="100" step="0.25" value="0" aria-label="Seek track"><span id="mdDur" class="mono">0:00</span></div>
      <div class="keys" style="margin-top:8px">
        <button id="mdShuf" aria-pressed="false">Shuf</button>
        <button id="mdPrev">&lt;|</button>
        <button id="mdPlay" aria-pressed="false">Play</button>
        <button id="mdNext">|&gt;</button>
        <button id="mdRep">All</button>
      </div>
      <div id="mdSecs" class="mdsecs" hidden></div>
      <div class="row" style="margin-top:8px">
        <label for="mdVol" class="lbl">Volume</label>
        <input id="mdVol" class="grow" type="range" min="-60" max="12" step="0.5" value="-6">
        <button id="mdVolDb" class="db">-6.0 dB</button>
        <button id="mdDmca" aria-pressed="false">Safe</button>
      </div>
    </div>
    <div class="panel">
      <div class="row"><label for="mdPl" class="lbl">Playlist</label><select id="mdPl" class="grow"></select></div>
      <div id="mdTracks" class="mdtracks"></div>
    </div>
  </section>
</main>
<footer><nav aria-label="Sections">
  <button id="t-mix" data-v="mix" aria-current="page">Mixer</button>
  <button id="t-pad" data-v="pad">Sends &amp; pad</button>
  <button id="t-sb" data-v="sb">Soundboard</button>
  <button id="t-md" data-v="md">Media</button>
  <button id="t-sc" data-v="sc">Scenes</button>
</nav></footer>
<div id="pinDlg" class="dialog" hidden>
  <form id="pinForm" role="dialog" aria-modal="true" aria-labelledby="pinTitle">
    <h2 id="pinTitle">Enter the pairing PIN</h2>
    <p>Find it in OpenMix under Settings, Remote &amp; Integrations. Scanning the QR code there pairs automatically.</p>
    <label for="pinInput" class="lbl">PIN</label>
    <input id="pinInput" type="tel" inputmode="numeric" autocomplete="one-time-code" maxlength="8">
    <button type="submit" class="on">Unlock remote</button>
  </form>
</div>
<script>
// Name-plate colours, same order and values as Theme::tapeColours.
const PLATE=['#55555d','#13808a','#2846c8','#6a2ab8','#c0287f','#7a7a1a','#b0561a','#c42a2a','#267f3c','#2b2b33','#3b506b','#1e3a8a','#0e9fb8','#4ab3f4','#4338ca','#8b2fc9','#b494f6','#a81c83','#f46890','#8f1d2c','#f46d3b','#e8a317','#6da817','#1fb88a','#734626','#e6dfcc'];
const MODE_NAMES=['1x','Restart','Loop','Hold'];
const $=id=>document.getElementById(id);
let ws=null,state=null,pollTimer=null,reconnectTimer=null,activeDrag=null,sbPage=0,selTarget='strip:1',snapArm='',failures=0;
const openFx=new Set();
let pin=(()=>{
  const u=new URL(location.href),qp=u.searchParams.get('pin');
  if(qp){localStorage.setItem('omx_pin',qp);u.searchParams.delete('pin');history.replaceState(null,'',u.pathname+u.search);}
  return localStorage.getItem('omx_pin')||'';
})();
function authHeaders(){const h={'Content-Type':'application/json'};if(pin)h['X-OpenMix-Pin']=pin;return h;}
function showPin(){$('pinDlg').hidden=false;$('pinInput').focus();}
function hidePin(){$('pinDlg').hidden=true;}
$('pinForm').addEventListener('submit',e=>{
  e.preventDefault();pin=$('pinInput').value.trim();localStorage.setItem('omx_pin',pin);hidePin();
  connectWs();poll();
});
document.addEventListener('keydown',e=>{if(e.key==='Escape'&&!$('pinDlg').hidden)hidePin();});

function textOn(hex){const h=(hex||'').toLowerCase();return(h==='#e6dfcc'||h==='#ffffff'||h==='#fffffe')?'#141414':'#fff';}
function fmtDb(v){return v<=-59.9?'-inf dB':(v>0?'+':'')+v.toFixed(1)+' dB';}
function meterPct(db){return db<=-60?0:Math.max(0,Math.min(100,(db+60)/60*100));}
function cmd(path,value){
  const m=JSON.stringify({path,value});
  if(ws&&ws.readyState===1)ws.send(m);
  else fetch('/api/command',{method:'POST',headers:authHeaders(),body:m}).then(r=>{if(r.status===401)showPin();}).catch(()=>{});
}
function press(btn,on){btn.classList.toggle('on',!!on);btn.setAttribute('aria-pressed',on?'true':'false');}
function toggle(path,cur){cmd(path,cur?0:1);}

$('btnTalk').onclick=()=>toggle('/openmix/talkback',state&&state.talkback);
$('btnDim').onclick=()=>toggle('/openmix/monitor/dim',state&&state.monitorDim);
$('btnMono').onclick=()=>toggle('/openmix/monitor/mono',state&&state.monitorMono);
$('btnAlt').onclick=()=>toggle('/openmix/monitor/alt',state&&state.monitorAlt);
$('btnRec').onclick=()=>toggle('/openmix/record',state&&state.recording);
$('btnMarker').onclick=()=>cmd('/openmix/marker/add',1);
$('btnReplay').onclick=()=>cmd('/openmix/replay/save',1);
document.querySelectorAll('footer button').forEach(b=>b.onclick=()=>{setView(b.dataset.v);render();});
function setView(v){
  document.querySelectorAll('.view').forEach(s=>s.hidden=(s.id!=='view-'+v)||!state);
  document.querySelectorAll('footer button').forEach(b=>{if(b.dataset.v===v)b.setAttribute('aria-current','page');else b.removeAttribute('aria-current');});
  window.scrollTo(0,0);
}
function curView(){return document.querySelector('footer button[aria-current]').dataset.v;}

function bindSlider(rng,key,onChange){
  const start=()=>{activeDrag=key;},end=()=>{if(activeDrag===key)activeDrag=null;};
  rng.addEventListener('pointerdown',start);rng.addEventListener('pointerup',end);rng.addEventListener('pointercancel',end);
  rng.addEventListener('touchstart',start,{passive:true});rng.addEventListener('touchend',end);
  rng.addEventListener('focus',start);rng.addEventListener('blur',end);
  rng.addEventListener('input',e=>onChange(parseFloat(e.target.value)));
}
function setSlider(rng,key,val){if(activeDrag!==key)rng.value=val;}
function setMeter(el,pk){
  el.querySelector('.cover').style.width=(100-meterPct(pk))+'%';
  el.querySelector('.clip').classList.toggle('hot',pk>=-0.2);
}
const METER='<div class="meter" aria-hidden="true"><i class="zones"></i><i class="cover"></i><i class="clip"></i></div>';
function faderRow(name){
  return '<div class="row"><span class="lbl">Fader</span><span class="grow"></span>'
    +'<button class="nudge" data-d="-0.5" aria-label="'+name+' fader down 0.5 dB">-</button>'
    +'<button class="db fdb" aria-label="'+name+' fader level, tap for 0 dB"></button>'
    +'<button class="nudge" data-d="0.5" aria-label="'+name+' fader up 0.5 dB">+</button></div>'
    +METER+'<input type="range" class="fdr" min="-60" max="12" step="0.5" aria-label="'+name+' fader">';
}
function esc(s){return String(s).replace(/[&<>"]/g,c=>({'&':'&amp;','<':'&lt;','>':'&gt;','"':'&quot;'}[c]));}
function wireFader(el,key,base){
  bindSlider(el.querySelector('.fdr'),key+'f',v=>{cmd(base+'/fader',v);el.querySelector('.fdb').textContent=fmtDb(v);});
  el.querySelector('.fdb').onclick=()=>cmd(base+'/fader',0);
  el.querySelectorAll('.nudge').forEach(nb=>nb.onclick=()=>{
    const cur=parseFloat(el.querySelector('.fdr').value)||0;
    cmd(base+'/fader',Math.max(-60,Math.min(12,cur+parseFloat(nb.dataset.d))));
  });
}
function syncFader(el,key,db){
  if(activeDrag!==key+'f')el.querySelector('.fdb').textContent=fmtDb(db);
  setSlider(el.querySelector('.fdr'),key+'f',db);
}

const FX=[['hpf','HPF'],['lpf','LPF'],['nr','NR'],['gate','Gate'],['eq','EQ'],['comp','Comp'],['deess','DS'],['duck','Duck'],['rev','Rev'],['lim','Lim']];
function syncLocks(el,channel){
  const mask=channel.controlLocks||0;
  for(const [selector,bit] of [['.fdr,.fdb,.nudge',1],['.mute',2],['[data-fx],.kmono,.inv',8],['.gn,.gdb',32],['.solo',64]]){
    el.querySelectorAll(selector).forEach(control=>control.disabled=!!(mask&bit));
  }
}
function syncFxKeys(el,channel){
  let active=0;
  el.querySelectorAll('[data-fx]').forEach(b=>{
    const id=b.dataset.fx;
    b.hidden=!!channel.hiddenFx?.includes(id)||!!(channel.hideProcessing&&(id==='eq'||id==='comp'));
    if(channel.fx){
      const on=!!channel.fx[id];
      if(on&&!b.hidden)active++;
      press(b,on);
    }
  });
  return active;
}
function syncStrip(parent,st){
  const key='s'+st.index,base='/openmix/strip/'+st.index;
  let el=parent.querySelector('[data-k="'+key+'"]');
  if(!el){
    const n=esc(st.name);
    el=document.createElement('article');el.className='ch';el.dataset.k=key;el.setAttribute('aria-label',st.name);
    el.innerHTML='<div class="chb">'+faderRow(n)
      +'<div class="keys"><button class="mute">Mute</button><button class="solo">Solo</button><button class="kmono">Mono</button>'
      +'<button class="inv" aria-label="Invert polarity">Ø</button><button class="fxb" aria-expanded="false">FX</button></div>'
      +'<div class="fx" hidden><div class="row"><label class="lbl" for="g'+key+'">Gain</label><input id="g'+key+'" type="range" class="gn grow" min="-24" max="24" step="0.5"><button class="db gdb" aria-label="'+n+' gain, tap for 0 dB"></button></div>'
      +'<div class="keys">'+FX.map(k=>'<button data-fx="'+k[0]+'" aria-pressed="false">'+k[1]+'</button>').join('')+'</div></div>'
      +'</div><div class="plate"><span></span></div>';
    wireFader(el,key,base);
    bindSlider(el.querySelector('.gn'),key+'g',v=>{cmd(base+'/gain',v);el.querySelector('.gdb').textContent=fmtDb(v);});
    el.querySelector('.gdb').onclick=()=>cmd(base+'/gain',0);
    el.querySelector('.mute').onclick=()=>toggle(base+'/mute',el.dataset.mute==='1');
    el.querySelector('.solo').onclick=()=>toggle(base+'/solo',el.dataset.solo==='1');
    el.querySelector('.kmono').onclick=()=>toggle(base+'/mono',el.dataset.mono==='1');
    el.querySelector('.inv').onclick=()=>toggle(base+'/invert',el.dataset.inv==='1');
    el.querySelector('.fxb').onclick=()=>{
      const open=!openFx.has(key);if(open)openFx.add(key);else openFx.delete(key);
      el.querySelector('.fx').hidden=!open;el.querySelector('.fxb').setAttribute('aria-expanded',open?'true':'false');
    };
    el.querySelectorAll('[data-fx]').forEach(b=>b.onclick=()=>toggle(base+'/fx/'+b.dataset.fx,b.classList.contains('on')));
    parent.appendChild(el);
  }
  el.dataset.mute=st.mute?'1':'0';el.dataset.solo=st.solo?'1':'0';el.dataset.mono=st.mono?'1':'0';el.dataset.inv=st.invert?'1':'0';
  const col=st.colourHex?('#'+st.colourHex):PLATE[((st.colour||0)%PLATE.length+PLATE.length)%PLATE.length],pl=el.querySelector('.plate');
  pl.style.background=col;pl.style.color=textOn(col);pl.querySelector('span').textContent=st.name;
  syncFader(el,key,st.faderDb);
  if(activeDrag!==key+'g')el.querySelector('.gdb').textContent=fmtDb(st.gainDb);
  setSlider(el.querySelector('.gn'),key+'g',st.gainDb);
  setMeter(el,st.peakDb??-100);
  press(el.querySelector('.mute'),st.mute);press(el.querySelector('.solo'),st.solo);
  press(el.querySelector('.kmono'),st.mono);press(el.querySelector('.inv'),st.invert);
  const n=syncFxKeys(el,st);
  syncLocks(el,st);
  const open=openFx.has(key),fb=el.querySelector('.fxb');
  fb.textContent=n?'FX '+n:'FX';fb.classList.toggle('on',n>0);fb.setAttribute('aria-expanded',open?'true':'false');
  el.querySelector('.fx').hidden=!open||!!st.hideProcessing;
  fb.hidden=!!st.hideProcessing;
  const chb=el.querySelector('.chb');chb.inert=!!st.locked;chb.style.opacity=st.locked?'0.5':'';
  el.setAttribute('aria-label',st.name+(st.locked?' (locked on the desk)':''));
}
function syncBus(parent,bs){
  const key='b_'+bs.name,base='/openmix/bus/'+bs.name;
  let el=parent.querySelector('[data-k="'+key+'"]');
  if(!el){
    el=document.createElement('article');el.className='ch';el.dataset.k=key;el.setAttribute('aria-label','Bus '+(bs.displayName||bs.name));
    el.innerHTML='<div class="chb">'+faderRow(esc(bs.displayName||bs.name))
      +'<div class="keys"><button class="mute">Mute</button><button class="beq" data-fx="eq">EQ</button><button class="bcmp" data-fx="comp">Comp</button><button class="norm" data-fx="norm">Norm</button><button class="tpl" data-fx="lim" aria-label="True-peak limit at -1 dBTP">TP</button></div>'
      +'</div><div class="plate"><span></span><small hidden>MON</small></div>';
    wireFader(el,key,base);
    el.querySelector('.mute').onclick=()=>toggle(base+'/mute',el.dataset.mute==='1');
    el.querySelector('.beq').onclick=()=>toggle(base+'/fx/eq',el.dataset.eq==='1');
    el.querySelector('.bcmp').onclick=()=>toggle(base+'/fx/comp',el.dataset.cmp==='1');
    el.querySelector('.norm').onclick=()=>toggle(base+'/norm',el.dataset.norm==='1');
    el.querySelector('.tpl').onclick=()=>toggle(base+'/truepeak',el.dataset.tpl==='1');
    parent.appendChild(el);
  }
  el.dataset.mute=bs.mute?'1':'0';el.dataset.eq=bs.eqOn?'1':'0';el.dataset.cmp=bs.compOn?'1':'0';el.dataset.norm=bs.normOn?'1':'0';el.dataset.tpl=bs.truePeakLimit?'1':'0';
  const pl=el.querySelector('.plate'),bcol=bs.colourHex?('#'+bs.colourHex):(bs.isVirtual?'#c22e2e':'#7a6c12');
  pl.style.background=bcol;pl.style.color=textOn(bcol);
  pl.querySelector('span').textContent=bs.displayName||bs.name;
  pl.querySelector('small').hidden=!bs.isMonitor;
  syncFader(el,key,bs.faderDb);
  setMeter(el,bs.peakDb??-100);
  press(el.querySelector('.mute'),bs.mute);press(el.querySelector('.beq'),bs.eqOn);press(el.querySelector('.bcmp'),bs.compOn);
  press(el.querySelector('.norm'),bs.normOn);press(el.querySelector('.tpl'),bs.truePeakLimit);
  syncFxKeys(el,bs);
  syncLocks(el,bs);
}
function syncList(div,items,keyOf,sync){
  const keys=items.map(keyOf);
  Array.from(div.children).forEach(ch=>{if(!keys.includes(ch.dataset.k))ch.remove();});
  items.forEach(it=>sync(div,it));
  keys.forEach((k,i)=>{const ch=Array.from(div.children).find(c=>c.dataset.k===k);if(ch&&ch!==div.children[i])div.insertBefore(ch,div.children[i]||null);});
}

// Sends & voice pad
function padPath(){const [k,id]=selTarget.split(':');return (k==='strip'?'/openmix/strip/':'/openmix/bus/')+id+'/pad';}
function curTarget(){
  if(!state)return null;
  const [k,id]=selTarget.split(':');
  return k==='strip'?(state.strips||[]).find(s=>String(s.index)===id):(state.buses||[]).find(b=>b.name===id);
}
$('target').onchange=e=>{selTarget=e.target.value;renderPad();};
for(let m=0;m<5;m++)$('m'+m).onclick=()=>cmd(padPath()+'/mode',m);
$('padReset').onclick=()=>cmd(padPath()+'/reset',1);
$('glide').onchange=e=>cmd(padPath()+'/glide',parseFloat(e.target.value));
function arm(m){snapArm=snapArm===m?'':m;press($('armSave'),snapArm==='save');press($('armClear'),snapArm==='clear');}
$('armSave').onclick=()=>arm('save');$('armClear').onclick=()=>arm('clear');
for(let i=0;i<4;i++)$('sn'+i).onclick=()=>{
  const t=curTarget(),saved=t&&t.pad&&t.pad.savedSnapshots&&t.pad.savedSnapshots[i];
  if(snapArm){cmd(padPath()+'/'+snapArm,i+1);arm('');return;}
  cmd(padPath()+(saved?'/snapshot':'/save'),i+1);
};
function readout(mode,x,y){
  const y01=(y+1)*0.5;
  if(mode===0){
    const t=x<-0.06?'Lo '+Math.round(-x*100)+'%':x>0.06?'Hi '+Math.round(x*100)+'%':'Flat';
    return ['TONE TILT',t,y01<=0.5?'BRIGHTNESS':'SLAPBACK ECHO',Math.round((y01<=0.5?y01:y01-0.5)*200)+'%'];
  }
  const pan=Math.round(x*100),pTxt=pan===0?'Center':(pan<0?'L ':'R ')+Math.abs(pan);
  if(mode===2){
    const u=(x+1)*0.5,v=y01;
    const w=[[1-u,1-v,'Warm'],[u,1-v,'Bright'],[1-u,v,'Radio'],[u,v,'Close']].map(c=>[c[0]*c[1],c[2]]).sort((a,b)=>b[0]-a[0]);
    return ['PRIMARY',w[0][1]+' '+Math.round(w[0][0]*100)+'%','SECONDARY',w[1][1]+' '+Math.round(w[1][0]*100)+'%'];
  }
  if(mode===3)return ['PLACEMENT',pTxt,'ROOM DISTANCE',Math.round(y01*100)+'%'];
  if(mode===4){
    const fr=-y,mag=Math.hypot(x,fr);
    if(mag<0.08)return ['AZIMUTH','In-head','SURROUND STAGE','Center'];
    const deg=Math.round(Math.atan2(x,fr)*180/Math.PI),ad=Math.abs(deg);
    const az=ad<=4?'Center 0°':ad>=176?'Rear 180°':(deg<0?'L ':'R ')+ad+'°';
    const sp=ad<=18?'C':ad<=62?(deg<0?'FL':'FR'):ad<=118?(deg<0?'SL':'SR'):ad<=165?(deg<0?'RL':'RR'):'RC';
    return ['AZIMUTH',az,'SURROUND STAGE',sp+' · '+(fr>0.25?'Front':fr<-0.25?'Rear':'Side')];
  }
  return ['PAN',pTxt,'STEREO WIDTH',Math.round(100+y01*100)+'%'];
}
const LEGENDS={0:['','SLAPBACK ECHO','','LO','','HI'],1:['','WIDE','','LEFT','','RIGHT'],2:['RADIO','','CLOSE MIC','WARM','','BRIGHT'],
  3:['','DISTANT ROOM','','LEFT','','RIGHT'],4:['REAR L','REAR','REAR R','FRONT L','CENTER','FRONT R']};
let padX=0,padY=-1;
function drawPuck(x,y,mode){
  padX=x;padY=y;
  $('puck').style.left=((x+1)*50)+'%';$('puck').style.top=((1-y)*50)+'%';
  const t=curTarget(),m=mode!==undefined?mode:(t&&t.pad?t.pad.mode:0);
  $('ring').hidden=m!==4;
  ['lTL','lTC','lTR','lBL','lBC','lBR'].forEach((id,i)=>$(id).textContent=(LEGENDS[m]||LEGENDS[1])[i]);
  const [la,va,lb,vb]=readout(m,x,y);
  $('rA').textContent=la;$('vA').textContent=va;$('rB').textContent=lb;$('vB').textContent=vb;
  $('xy').setAttribute('aria-valuenow',String(Math.round(x*100)));
  $('xy').setAttribute('aria-valuetext',la+' '+va+', '+lb+' '+vb);
}
function sendXy(x,y){
  x=Math.max(-1,Math.min(1,x));y=Math.max(-1,Math.min(1,y));
  cmd(padPath()+'/x',x);cmd(padPath()+'/y',y);drawPuck(x,y);
}
(()=>{
  const xy=$('xy');let down=false;
  const at=e=>{const r=xy.getBoundingClientRect();sendXy(((e.clientX-r.left)/r.width)*2-1,1-((e.clientY-r.top)/r.height)*2);};
  xy.addEventListener('pointerdown',e=>{down=true;activeDrag='xy';xy.setPointerCapture(e.pointerId);at(e);});
  xy.addEventListener('pointermove',e=>{if(down)at(e);});
  const up=()=>{down=false;if(activeDrag==='xy')activeDrag=null;};
  xy.addEventListener('pointerup',up);xy.addEventListener('pointercancel',up);
  xy.addEventListener('dblclick',()=>cmd(padPath()+'/reset',1));
  xy.addEventListener('keydown',e=>{
    const d={ArrowLeft:[-.05,0],ArrowRight:[.05,0],ArrowUp:[0,.05],ArrowDown:[0,-.05]}[e.key];
    if(d){e.preventDefault();sendXy(padX+d[0],padY+d[1]);}
    else if(e.key==='Home'){e.preventDefault();cmd(padPath()+'/reset',1);}
  });
})();
function renderPad(){
  const sel=$('target'),targets=[];
  (state.strips||[]).forEach(s=>targets.push(['strip:'+s.index,s.name,s]));
  (state.buses||[]).forEach(b=>targets.push(['bus:'+b.name,'Bus '+(b.displayName||b.name),b]));
  if(!targets.some(t=>t[0]===selTarget)&&targets.length)selTarget=targets[0][0];
  const sig=targets.map(t=>t[0]+t[1]+((t[2].pad&&(t[2].pad.activeModes||[]).some(Boolean))?'*':'')).join('|');
  if(sel.dataset.sig!==sig){
    sel.dataset.sig=sig;sel.innerHTML='';
    targets.forEach(t=>{const o=document.createElement('option');o.value=t[0];
      o.textContent=t[1]+((t[2].pad&&(t[2].pad.activeModes||[]).some(Boolean))?' (pad in use)':'');sel.appendChild(o);});
  }
  sel.value=selTarget;
  const cur=curTarget(),isStrip=selTarget.startsWith('strip:');
  const showSends=!!(cur&&isStrip&&cur.sends&&!cur.hideSends&&!cur.locked);
  $('sendsBox').hidden=!showSends;
  $('sendsBox').inert=!!(cur?.controlLocks&4);
  $('sendsBox').style.opacity=(cur?.controlLocks&4)?'0.5':'';
  const padHidden=cur?.hiddenFx?.includes('pad');
  const padOn=!!(cur&&cur.pad&&cur.padEnabled!==false&&!padHidden&&!cur.locked&&!(cur.controlLocks&8));
  $('padBox').hidden=!padOn;
  $('padOff').hidden=!(cur&&(cur.padEnabled===false||padHidden||cur.locked||(cur.controlLocks&8)));
  $('padOff').textContent=(cur?.locked||(cur?.controlLocks&8))?'Voice pad locked on the desk.':padHidden?'Voice pad controls are hidden on the desk.':'The voice pad is switched off on this channel.';
  if(showSends){
    const list=$('sends');
    syncList(list,cur.sends,sn=>'snd_'+selTarget+'_'+sn.bus,(div,sn)=>{
      const k='snd_'+selTarget+'_'+sn.bus,base='/openmix/strip/'+cur.index;
      let row=div.querySelector('[data-k="'+k+'"]');
      if(!row){
        const n=esc(sn.displayName||sn.bus);
        row=document.createElement('div');row.className='send';row.dataset.k=k;
        row.innerHTML='<button aria-pressed="false">'+n+'</button><input type="range" min="-60" max="12" step="0.5" aria-label="Send level to '+n+'"><button class="db" aria-label="Send level to '+n+', tap for 0 dB"></button>';
        row.children[0].onclick=()=>toggle(base+'/send/'+sn.bus,row.dataset.on==='1');
        row.children[2].onclick=()=>cmd(base+'/sendlevel/'+sn.bus,0);
        bindSlider(row.children[1],k,v=>{cmd(base+'/sendlevel/'+sn.bus,v);row.children[2].textContent=fmtDb(v);});
        div.appendChild(row);
      }
      row.dataset.on=sn.on?'1':'0';press(row.children[0],sn.on);
      row.children[0].textContent=(sn.displayName||sn.bus)+(sn.blockedBy?' (locked)':'');
      row.title=sn.blockedBy?'Protected from '+sn.blockedBy+' in the routing matrix':'';
      for(const control of row.children)control.disabled=!!sn.blockedBy;
      setSlider(row.children[1],k,sn.db);
      if(activeDrag!==k)row.children[2].textContent=fmtDb(sn.db);
    });
  }
  if(padOn){
    const p=cur.pad;
    for(let m=0;m<5;m++){const b=$('m'+m);press(b,p.mode===m);b.classList.toggle('used',!!(p.activeModes&&p.activeModes[m]));}
    for(let s=0;s<4;s++){
      const b=$('sn'+s),saved=!!(p.savedSnapshots&&p.savedSnapshots[s]);
      b.classList.toggle('used',saved);press(b,saved&&p.activeSnapshot===s);
      b.setAttribute('aria-label','Snapshot '+(s+1)+(saved?', saved':', empty'));
    }
    const g=$('glide');
    if(document.activeElement!==g){const v=p.glideSec??0.5;g.value=v<0.05?'0':v<0.35?'0.25':v<0.75?'0.5':v<1.5?'1':v<3?'2':'4';}
    if(activeDrag!=='xy')drawPuck(p.x||0,p.y??-1,p.mode||0);
  }
}

// Soundboard
function setPage(p){sbPage=p;for(let i=0;i<4;i++)press($('pg'+i),i===p);renderSoundboard();}
for(let i=0;i<4;i++)$('pg'+i).onclick=()=>setPage(i);
$('sbStop').onclick=()=>cmd('/openmix/soundboard/stop',1);
$('sbVolDb').onclick=()=>cmd('/openmix/soundboard/volume',0);
bindSlider($('sbVol'),'sbVol',v=>{cmd('/openmix/soundboard/volume',v);$('sbVolDb').textContent=fmtDb(v);});
function renderSoundboard(){
  const vol=state.soundboardVolumeDb??0;
  setSlider($('sbVol'),'sbVol',vol);
  if(activeDrag!=='sbVol')$('sbVolDb').textContent=fmtDb(vol);
  const grid=$('pads'),names=state.soundboardNames||[],playing=state.soundboardPlaying||[],modes=state.soundboardModes||[],prog=state.soundboardProgress||[],durs=state.soundboardDurations||[],cols=state.soundboardColours||[],tags=state.soundboardTags||[];
  if(grid.children.length!==10){
    grid.innerHTML='';
    for(let i=0;i<10;i++){
      const b=document.createElement('button');b.className='pad';
      b.innerHTML='<span class="pn"></span><small></small><i class="bar" aria-hidden="true"></i><i class="prog" aria-hidden="true"></i>';
      const held=new Map();
      const play=key=>{
        if(held.has(key))return;
        const pad=sbPage*10+i+1;
        held.set(key,pad);
        cmd('/openmix/soundboard/'+pad+'/play',1);
      };
      const release=key=>{
        const pad=held.get(key);
        if(!held.delete(key))return;
        cmd('/openmix/soundboard/'+pad+'/release',1);
      };
      const releaseAll=()=>{for(const key of held.keys())release(key);};
      b.addEventListener('pointerdown',e=>{b.setPointerCapture(e.pointerId);play(e.pointerId);});
      for(const event of ['pointerup','pointercancel','lostpointercapture'])
        b.addEventListener(event,e=>release(e.pointerId));
      b.addEventListener('keydown',e=>{if((e.key==='Enter'||e.key===' ')&&!e.repeat){e.preventDefault();play(e.key);}});
      b.addEventListener('keyup',e=>{if(e.key==='Enter'||e.key===' '){e.preventDefault();release(e.key);}});
      b.addEventListener('blur',()=>{release('Enter');release(' ');});
      window.addEventListener('blur',releaseAll);
      window.addEventListener('pagehide',releaseAll);
      grid.appendChild(b);
    }
  }
  for(let i=0;i<10;i++){
    const idx=sbPage*10+i,b=grid.children[i],has=!!(names[idx]&&names[idx].length);
    b.classList.toggle('on',!!playing[idx]);b.classList.toggle('empty',!has);
    b.querySelector('.pn').textContent=has?names[idx]:'Pad '+(idx+1);
    const dur=durs[idx]>0?durs[idx].toFixed(1)+'s':'';
    const sub=has?[dur,tags[idx]||(MODE_NAMES[modes[idx]||0]||'')].filter(Boolean).join(' \u00b7 '):'Empty';
    b.querySelector('small').textContent=sub;
    b.querySelector('.bar').style.background=cols[idx]||'var(--amber)';
    b.querySelector('.prog').style.width=playing[idx]?Math.round((prog[idx]||0)*100)+'%':'0';
    b.setAttribute('aria-label',(has?names[idx]:'Empty pad '+(idx+1))+(playing[idx]?', playing':''));
  }
}

function renderScenes(){
  const sc=$('scenes'),scenes=state.scenes||[];
  const sig=JSON.stringify([scenes,state.currentScene]);
  if(sc.dataset.sig===sig)return;
  sc.dataset.sig=sig;sc.innerHTML='';
  if(!scenes.length){const p=document.createElement('p');p.className='note';p.textContent='No scenes saved yet. Save one with New in the OpenMix header.';sc.appendChild(p);return;}
  scenes.forEach((name,i)=>{
    const active=state.currentScene===i,b=document.createElement('button');
    if(active)b.className='on';
    b.setAttribute('aria-pressed',active?'true':'false');
    const s=document.createElement('span');s.textContent=name;b.appendChild(s);
    if(active){const t=document.createElement('small');t.textContent='Active';b.appendChild(t);}
    b.onclick=()=>cmd('/openmix/scene/'+(i+1),1);
    sc.appendChild(b);
  });
}

function fmtTime(sec){
  sec=Math.max(0,Math.floor(sec||0));
  const h=Math.floor(sec/3600),m=Math.floor((sec%3600)/60),s=sec%60;
  return h>0?(h+':'+String(m).padStart(2,'0')+':'+String(s).padStart(2,'0')):(m+':'+String(s).padStart(2,'0'));
}
$('mdPlay').onclick=()=>cmd('/openmix/media/playpause',1);
$('mdPrev').onclick=()=>cmd('/openmix/media/prev',1);
$('mdNext').onclick=()=>cmd('/openmix/media/next',1);
$('mdShuf').onclick=()=>toggle('/openmix/media/shuffle',state&&state.media&&state.media.shuffle);
$('mdRep').onclick=()=>cmd('/openmix/media/repeat',(((state&&state.media?state.media.repeat:1)+1)%3));
$('mdDmca').onclick=()=>toggle('/openmix/media/dmca',state&&state.media&&state.media.dmcaSafe);
$('mdVolDb').onclick=()=>cmd('/openmix/media/volume',0);
bindSlider($('mdVol'),'mdVol',v=>{cmd('/openmix/media/volume',v);$('mdVolDb').textContent=fmtDb(v);});
bindSlider($('mdScrub'),'mdScrub',v=>{const m=state?.media||{};cmd('/openmix/media/seek',(m.trimStartSec||0)+v*(m.speed||1));$('mdPos').textContent=fmtTime(v);});
$('mdPl').onchange=e=>cmd('/openmix/media/playlist',parseInt(e.target.value,10)||0);

function renderMedia(){
  const m=(state&&state.media)||{};
  $('mdTitle').textContent=m.title||'No media loaded';
  $('mdSub').textContent=m.artist||(m.hasVideo?'Video track':((m.tracks&&m.tracks.length)?'Ready':'Load media in OpenMix'));
  const art=$('mdArt');
  if(m.hasArt&&m.trackId){
    const src='/api/media/art?t='+encodeURIComponent(m.trackId)+(pin?'&pin='+encodeURIComponent(pin):'');
    if(art.dataset.src!==src){art.dataset.src=src;art.src=src;}
    art.hidden=false;
  }else{art.hidden=true;art.removeAttribute('src');art.dataset.src='';}
  const secBox=$('mdSecs'),secs=m.sections||[],secSig=JSON.stringify([m.trackId,secs]);
  if(secBox.dataset.sig!==secSig){
    secBox.dataset.sig=secSig;secBox.innerHTML='';
    secs.forEach((s,i)=>{
      const b=document.createElement('button');b.textContent=s.name||('Sec '+(i+1));
      if(s.colour)b.style.borderLeftColor=s.colour;
      b.onclick=()=>cmd('/openmix/media/section',i);
      secBox.appendChild(b);
    });
    secBox.hidden=!secs.length;
  }
  const dur=m.durationSec||0,t0=m.trimStartSec||0,pos=Math.max(0,(m.positionSec||0)-t0)/(m.speed||1);
  $('mdScrub').max=Math.max(1,dur);
  setSlider($('mdScrub'),'mdScrub',Math.min(dur,pos));
  if(activeDrag!=='mdScrub')$('mdPos').textContent=fmtTime(pos);
  $('mdDur').textContent=fmtTime(dur);
  press($('mdPlay'),!!m.playing);
  $('mdPlay').textContent=m.playing?'Pause':'Play';
  press($('mdShuf'),!!m.shuffle);
  const r=m.repeat??1;$('mdRep').textContent=r===2?'1x':r===1?'All':'Off';press($('mdRep'),r!==0);
  press($('mdDmca'),!!m.dmcaSafe);
  const vol=m.volumeDb??-6;setSlider($('mdVol'),'mdVol',vol);
  if(activeDrag!=='mdVol')$('mdVolDb').textContent=fmtDb(vol);

  const pls=m.playlists||[],plSel=$('mdPl'),plSig=JSON.stringify([pls,m.activePlaylistIndex]);
  if(plSel.dataset.sig!==plSig){
    plSel.dataset.sig=plSig;plSel.innerHTML='';
    pls.forEach((n,i)=>{const o=document.createElement('option');o.value=i;o.textContent=n;if(i===m.activePlaylistIndex)o.selected=true;plSel.appendChild(o);});
  }

  const list=$('mdTracks'),tr=m.tracks||[],td=m.trackDurations||[],sig=m.catalogRevision==null?JSON.stringify([tr,td,m.activeTrackIndex]):m.catalogRevision+":"+m.activeTrackIndex;
  if(list.dataset.sig!==sig){
    list.dataset.sig=sig;list.innerHTML='';
    if(!tr.length){const p=document.createElement('p');p.className='note';p.textContent='No tracks in this playlist.';list.appendChild(p);return;}
    tr.forEach((name,i)=>{
      const b=document.createElement('button');b.className='mdtr'+(i===m.activeTrackIndex?' on':'');
      const sp=document.createElement('span');sp.textContent=name;b.appendChild(sp);
      const sm=document.createElement('small');sm.textContent=fmtTime(td[i]||0);b.appendChild(sm);
      b.onclick=()=>cmd('/openmix/media/track',i);
      list.appendChild(b);
    });
  }
}

function render(){
  if(!state)return;
  if(!$('loading').hidden){$('loading').hidden=true;setView(curView());}
  press($('btnTalk'),state.talkback);press($('btnDim'),state.monitorDim);press($('btnMono'),state.monitorMono);
  press($('btnAlt'),state.monitorAlt);press($('btnRec'),state.recording);
  const monitorLocked=(state.buses||[]).some(b=>b.isMonitor&&(b.controlLocks&4));
  for(const name of ['btnDim','btnMono','btnAlt']) $(name).disabled=monitorLocked;
  $('btnRec').textContent=state.recording?'Recording':'Record';
  $('btnMarker').hidden=!state.recording;
  $('btnMarker').textContent='Add marker '+((state.markerCount||0)+1);
  if(typeof state.cpuPercent==='number'){$('cpu').hidden=false;$('cpu').textContent='CPU '+state.cpuPercent+'%';}
  const strips=state.strips||[],buses=state.buses||[];
  $('inCount').textContent=strips.length;$('outCount').textContent=buses.length;
  $('noStrips').hidden=strips.length>0;
  switch(curView()){
    case 'mix':
      syncList($('strips'),strips,s=>'s'+s.index,syncStrip);
      syncList($('buses'),buses,b=>'b_'+b.name,syncBus);
      break;
    case 'pad':renderPad();break;
    case 'md':renderMedia();break;
    case 'sb':renderSoundboard();break;
    case 'sc':renderScenes();break;
  }
}
function setConn(kind,txt){
  const c=$('conn');c.classList.toggle('ok',kind==='ok');c.classList.toggle('bad',kind==='bad');
  $('status').textContent=txt;
  $('banner').hidden=kind!=='bad';
}
function startPolling(){if(!pollTimer)pollTimer=setInterval(poll,900);}
function poll(){
  const connection=ws;
  fetch('/api/state',{headers:authHeaders()}).then(r=>{
    if(connection!==ws||ws?.readyState===1)return;
    if(r.status===401){showPin();throw new Error('auth');}
    return r.json();
  }).then(j=>{
    if(!j||connection!==ws||ws?.readyState===1)return;
    failures=0;hidePin();state=j;render();
    if(!ws||ws.readyState!==1)setConn('ok','Connected');
  }).catch(e=>{if(connection===ws&&ws?.readyState!==1&&e.message!=='auth'&&++failures>=2)setConn('bad','Offline');});
}
function connectWs(){
  clearTimeout(reconnectTimer);
  if(ws){
    ws.onopen=ws.onmessage=ws.onerror=ws.onclose=null;
    ws.close();
    ws=null;
  }
  try{
    ws=new WebSocket('ws://'+location.host+'/ws?compact=1'+(pin?'&pin='+encodeURIComponent(pin):''));
    ws.onopen=()=>{failures=0;hidePin();setConn('ok','Live');if(pollTimer){clearInterval(pollTimer);pollTimer=null;}};
    ws.onmessage=e=>{
      const m=JSON.parse(e.data);
      if(m.type==='auth_error'){showPin();ws.close();return;}
      if(m.type==='markerResult')$('status').textContent=m.ok?'Marker saved':(m.error||'Marker failed');
      if(m.type==='replayResult'){
        $('status').textContent=m.ok?'Replay saved':(m.error||'Replay failed');
      }
      if(m.type==='state'){
        const next=m.state;
        if(next.media&&!next.media.tracks&&state?.media){
          next.media.tracks=state.media.tracks;
          next.media.trackDurations=state.media.trackDurations;
        }
        state=next;render();
      }
    };
    ws.onclose=()=>{if(!state||failures)setConn('bad','Offline');else setConn('','Reconnecting');startPolling();reconnectTimer=setTimeout(connectWs,2000);};
    ws.onerror=()=>startPolling();
  }catch(_){startPolling();}
}
connectWs();poll();
</script></body></html>)HTML";

// Browser control page, served at http://<controller>:8080/
// Uses the same REST API and token as the Android app. The page itself holds no
// secrets; every /api call still needs the API_TOKEN from config.h.
#pragma once
#include <pgmspace.h>

static const char WEB_UI_HTML[] PROGMEM = R"WEBUI(<!DOCTYPE html>
<html lang="en"><head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>VFD Control</title>
<style>
/* dark gray, bright text: easy to read on a tablet in the shop (the app uses the same colours) */
:root{--bg:#2c2f34;--card:#373b41;--line:#50555d;--text:#ffffff;--dim:#d2d5da;--inset:#202327;--fwd:#2e7d32;--rev:#1565c0;--stop:#c62828;--coast:#6a1b9a;--reset:#ef6c00;--warn:#f9a825}
*{box-sizing:border-box}
body{margin:0;font:16px/1.35 system-ui,-apple-system,Segoe UI,Roboto,sans-serif;background:var(--bg);color:var(--text)}
header{display:flex;align-items:center;gap:12px;padding:10px 16px;background:var(--card);border-bottom:1px solid var(--line);position:sticky;top:0;z-index:2}
header h1{font-size:18px;margin:0;flex:1}
.dot{width:12px;height:12px;border-radius:50%;background:#666;display:inline-block}
.dot.ok{background:#43a047}.dot.bad{background:var(--stop)}
nav{display:flex;gap:4px;padding:8px 16px 0}
nav button{flex:1;background:none;border:0;border-bottom:3px solid transparent;color:var(--dim);padding:10px;font-size:15px;cursor:pointer}
nav button.on{color:var(--text);border-color:#8cc4ff}
main{padding:16px 16px 72px;max-width:1100px;margin:0 auto}
section{display:none}section.on{display:block}
.grid{display:grid;gap:16px;grid-template-columns:minmax(0,1fr);align-items:start}
.col{display:flex;flex-direction:column;gap:16px;min-width:0}
@media(min-width:760px){.grid{grid-template-columns:minmax(0,1fr) minmax(0,1fr)}}
.card{background:var(--card);border:1px solid var(--line);border-radius:12px;padding:16px}
.card h2{font-size:14px;font-weight:600;color:var(--dim);margin:0 0 10px;text-transform:uppercase;letter-spacing:.05em}
.big{font-size:52px;font-weight:700;font-variant-numeric:tabular-nums}
.unit{font-size:20px;color:var(--dim);margin-left:4px}
.state{font-size:20px;font-weight:600}
.kv{display:grid;grid-template-columns:1fr auto;gap:6px 16px;font-variant-numeric:tabular-nums}
.kv div:nth-child(odd){color:var(--dim)}
.row{display:flex;gap:8px;margin-top:10px}
.row>*{flex:1}
button.b{border:0;border-radius:10px;color:#fff;font-size:16px;font-weight:600;padding:0 10px;height:48px;cursor:pointer;touch-action:none;user-select:none;-webkit-user-select:none}
button.b:active,button.b.held{filter:brightness(1.3)}
button.b:disabled{opacity:.4}
.fwd{background:var(--fwd)}.rev{background:var(--rev)}.stop{background:var(--stop);height:64px!important;font-size:20px!important}
.coast{background:var(--coast)}.reset{background:var(--reset)}.jog{background:#546e7a}.arrow{background:#546e7a;flex:0 0 auto;min-width:44px}.go{background:#4f8cff}
.target{display:flex;align-items:center;gap:8px;margin-top:10px}
.target input{flex:1;min-width:0;width:0;font-size:28px;font-weight:700;text-align:center;background:var(--inset);color:var(--text);border:1px solid var(--line);border-radius:10px;height:56px}
input,select{font-size:16px;background:var(--inset);color:var(--text);border:1px solid var(--line);border-radius:8px;padding:10px}
label{display:block;color:var(--dim);font-size:14px;margin:10px 0 4px}
#set input[type=password],#set input#wSsid{width:100%}
#warnbar{display:none;position:fixed;bottom:0;left:0;right:0;background:#3a2f0b;color:var(--warn);padding:10px 16px;cursor:pointer;border-top:1px solid #5c4a12}
#warnlist{display:none;margin-top:8px;color:var(--text)}
#warnlist li{margin:4px 0}
.note{color:var(--dim);font-size:13px;margin-top:12px}
.msg{margin-top:8px;color:var(--dim);min-height:1.3em}
.err{color:#ff8a80}
.drow{display:grid;grid-template-columns:5.5em 1fr auto;gap:2px 12px;padding:9px 4px;border-bottom:1px solid var(--line);cursor:pointer}
.drow:hover{background:#41464d}.drow .c{color:var(--dim);font-variant-numeric:tabular-nums}.drow .v{text-align:right;font-variant-numeric:tabular-nums}
.drow .r{grid-column:2/4;font-size:12px;color:var(--dim)}.drow.diff .v{color:var(--warn)}.drow.lock{cursor:default}.drow.bad .v{color:#ff8a80}
.dgroup{margin-top:18px}.dgroup h3{font-size:16px;margin:0 0 2px}.dgroup .gn{font-size:12px;color:var(--dim)}
dialog{background:var(--card);color:var(--text);border:1px solid var(--line);border-radius:12px;padding:18px;max-width:440px;width:92vw}
dialog::backdrop{background:#000a}dialog input,dialog select{width:100%}
#logBox{user-select:text;-webkit-user-select:text;font:12px/1.45 ui-monospace,Menlo,Consolas,monospace;background:var(--inset);border:1px solid var(--line);border-radius:8px;padding:10px;height:62vh;overflow:auto;white-space:pre-wrap;word-break:break-word}
#logBox .t{color:var(--dim)}#logBox .f{color:#ff8a80}#logBox .ok{color:#9ccc65}
</style></head><body>
<header><span id="conn" class="dot"></span><h1>VFD Control</h1><span id="hdr" class="state"></span></header>
<nav><button data-t="run" class="on">Run</button><button data-t="mon">Monitor</button><button data-t="drv">Drive</button><button data-t="par">Params</button><button data-t="log">Log</button><button data-t="set">Setup</button></nav>
<main>
<section id="run" class="on"><div class="grid">
 <div class="col"><div class="card">
  <h2>Output</h2>
  <div><span class="big" id="outHz">--</span><span class="unit">Hz</span></div>
  <div class="state" id="runState">--</div>
  <div style="margin-top:10px;cursor:pointer" id="spBox" title="Tap to enter the speed dial reading"><span class="big" id="spRpm" style="font-size:40px">--</span><span class="unit" id="spUnit">rpm spindle</span>
   <div class="note" id="spSrc" style="margin-top:2px"></div></div>
  <div class="kv" style="margin-top:10px">
   <div>Motor speed</div><div id="rpm">--</div>
   <div>Current</div><div id="outA">--</div>
   <div>Output voltage</div><div id="outV">--</div>
  </div>
  <div class="row"><button class="b jog" id="spEditBtn">Spindle speed setting</button></div>
 </div>
 <div class="card">
  <h2>Target frequency (0 – <span id="lim">60</span> Hz)</h2>
  <div class="target">
   <button class="b arrow" data-step="-1">−1</button><button class="b arrow" data-step="-0.1">−.1</button>
   <input id="target" inputmode="decimal" value="0.0">
   <button class="b arrow" data-step="0.1">+.1</button><button class="b arrow" data-step="1">+1</button>
  </div>
  <div class="note" id="tgtRpm" style="margin-top:6px;font-size:15px"></div>
  <div class="row"><button class="b go" id="sendHz">Set frequency</button></div>
  <div class="note">Type a value and press Enter or Set, or use the arrows. The controller remembers the last frequency.</div>
  <div class="msg" id="hzMsg"></div>
 </div></div>
 <div class="col"><div class="card">
  <h2>Control</h2>
  <div class="row"><button class="b rev" data-cmd="reverse">◀ REVERSE</button><button class="b fwd" data-cmd="forward">FORWARD ▶</button></div>
  <div class="row"><button class="b stop" data-cmd="stop">STOP</button></div>
  <div class="row"><button class="b coast" data-cmd="coast_stop">COAST STOP</button><button class="b reset" data-cmd="fault_reset">FAULT RESET</button></div>
  <div class="row"><button class="b jog" data-jog="jog_reverse">◀ JOG REV (hold)</button><button class="b jog" data-jog="jog_forward">JOG FWD (hold) ▶</button></div>
  <div class="msg" id="cmdMsg"></div>
  <div class="msg" id="ownerMsg"></div>
  <div class="note">The hard-wired E-stop is the primary emergency stop. This page is not a safety device. Keep this tab in front while the motor runs: if the browser stops sending heartbeats for <span class="hbS">2</span> s, the controller stops the drive.</div>
 </div></div>
</div>
<dialog id="stopDlg"><form method="dialog">
 <div style="font-weight:600;color:var(--warn)">Motor shut down</div>
 <div id="stopTxt" style="margin-top:8px"></div>
 <div class="row"><button class="b go" value="ok">OK</button></div>
</form></dialog>
<dialog id="spDlg"><form method="dialog">
 <div style="font-weight:600">Spindle speed</div>
 <div class="note" style="margin-top:4px">Enter the spindle speed the head gives with the motor at <span class="spHz">60</span> Hz: the Varispeed dial reading (high or low range scale), or the speed chart's figure for the belt position. The spindle speed shown is that × output Hz ÷ <span class="spHz">60</span>. Change it whenever you move the dial, the belt or the range.</div>
 <label>Spindle rpm at <span class="spHz">60</span> Hz (0 = don't show)</label><input id="spDial" inputmode="numeric">
 <label>Note (optional, e.g. "high range")</label><input id="spNote" maxlength="40">
 <label>Motor nameplate: rpm at Hz</label>
 <div class="row" style="margin:0"><input id="spMr" inputmode="numeric" style="flex:1"><input id="spMh" inputmode="numeric" style="flex:1"></div>
 <div class="msg" id="spMsg"></div>
 <div class="row"><button class="b jog" value="cancel" formnovalidate>Cancel</button><button class="b go" id="spSave" type="button">Save</button></div>
</form></dialog>
</section>

<section id="mon"><div class="card"><h2>Drive monitor</h2><p class="msg" id="drvName"></p><div class="kv" id="monList"></div></div></section>

<section id="drv"><div class="card">
 <h2>Drive settings</h2>
 <div id="dName" style="font-weight:600"></div>
 <div class="note" style="margin-top:4px">The settings are read from the drive when this tab opens. Click a setting to change it. Amber marks a value that differs from the recommended one in the drive file. The drive must be stopped to change settings.</div>
 <div class="row" style="align-items:center"><button class="b go" id="dRead" style="flex:0 0 auto;min-width:140px">Read again</button><span class="msg" id="dMsg" style="margin:0"></span></div>
 <div id="dList"></div>
 <div class="note" id="dFoot"></div>
</div>
<dialog id="dEdit"><form method="dialog" id="dForm">
 <div style="font-weight:600" id="eTitle"></div><div class="note" id="eNote" style="margin-top:4px"></div>
 <div id="eCur" style="margin-top:10px"></div>
 <label id="eLab">New value</label><div id="eIn"></div>
 <div class="msg" id="eMsg"></div>
 <div class="row"><button class="b jog" value="cancel" formnovalidate>Cancel</button><button class="b jog" id="eRec" type="button">Use recommended</button><button class="b go" id="eWrite" type="button">Write</button></div>
</form></dialog>
</section>

<section id="par"><div class="grid">
 <div class="card">
  <h2>Read / write a parameter</h2>
  <label>Parameter code</label><input id="pCode" placeholder="P0.06">
  <label>Value (raw register value, e.g. 6000 for 60.00 Hz)</label><input id="pVal" inputmode="numeric">
  <label id="pPersistRow" style="display:none;align-items:center;gap:8px"><input type="checkbox" id="pPersist"> Save to EEPROM (survives power-off)</label>
  <div class="row"><button class="b jog" id="pRead">Read</button><button class="b go" id="pWrite">Write</button></div>
  <div class="msg" id="pMsg"></div>
  <div class="note">Writes go to the drive immediately. Stop the motor before changing parameters.</div>
 </div>
</div></section>

<section id="log"><div class="card">
 <h2>Controller log</h2>
 <div class="row" style="margin:0 0 10px"><button class="b jog" id="logPause">Pause</button><button class="b jog" id="logClear">Clear</button><button class="b jog" id="logCopy">Copy</button><button class="b jog" id="logSave">Save</button>
 <label style="display:flex;align-items:center;gap:6px;margin:0;flex:0 0 auto"><input type="checkbox" id="logFollow" checked> follow</label></div>
 <div id="logBox"></div>
 <div class="note">The same lines as the controller's serial port. This page only watches: it does not keep the motor running.</div>
</div></section>

<section id="set"><div class="grid">
<div class="card" id="firstRun" style="display:none;border-color:var(--warn)">
 <h2>First-time setup</h2>
 <div class="note">This controller has no API token yet. Choose one: the app and this page send it with every command, so only devices that know it can run the drive. Write it down. Also change the hotspot password from the starting one, which every new controller has.</div>
 <label>API token (8-64 characters, no spaces)</label>
 <div class="row" style="margin:0"><input id="frTok" autocomplete="off" style="flex:3"><button class="b jog" id="frGen" style="flex:1">New</button></div>
 <label>New hotspot password (8-63 characters)</label><input id="frPass" autocomplete="off" placeholder="leave empty to keep the current one">
 <div class="row"><button class="b go" id="frSave">Finish setup</button></div>
 <div class="msg" id="frMsg"></div>
</div>
<div class="card">
 <h2>Connection</h2>
 <label>API token</label><input id="token" type="password" autocomplete="off">
 <div class="row"><button class="b go" id="saveTok">Save</button><button class="b jog" id="chgTok">Change the controller's token</button></div>
 <div class="msg" id="setMsg"></div>
 <div class="note">The token is kept in this browser only. "Change the controller's token" sets the controller to the token typed here (other devices then need it too). Forgotten the token? Hold the controller's BOOT button for 15 s: the token is cleared and the hotspot password goes back to the starting one, then set up again here.</div>
</div>
<div class="card">
 <h2>Heartbeat timeout</h2>
 <label>Stop the motor when the app or this page goes quiet for (1 to 10 s)</label><input id="hbTo" inputmode="decimal" style="width:100%">
 <div class="row"><button class="b go" id="hbSave">Save</button></div>
 <div class="msg" id="hbMsg"></div>
 <div class="note">Default <span id="hbDef">2</span> s. Raise it a little if the motor stops by itself with "stopped by watchdog" while the tablet is fine, for example over weak WiFi. Longer means the motor keeps running longer after the tablet really is lost.</div>
</div>
<div class="card">
 <h2>Drive</h2>
 <div class="kv" id="drvNow"></div>
 <label>Drive</label><select id="drvSel" style="width:100%"></select>
 <label>Modbus address (0 = the drive file's)</label><input id="drvAddr" type="number" min="0" max="247" style="width:100%">
 <div class="row"><button class="b go" id="drvUse">Use this drive</button><button class="b jog" id="drvDel">Delete uploaded</button></div>
 <label>Add a drive file (.json)</label><input id="drvFile" type="file" accept=".json,application/json" style="width:100%">
 <div class="row"><button class="b jog" id="drvUp">Upload</button></div>
 <div class="msg" id="drvMsg"></div>
 <div class="note">Every built-in drive file is in the firmware; others can be uploaded (see docs/ADDING_A_DRIVE.md: Claude can write one from your drive's manual). Changing the drive restarts the controller and is refused while the motor runs. Set the drive's own comms settings (address, baud rate, format) to match the drive file on its keypad first.</div>
</div>
<div class="card">
 <h2>Firmware update</h2>
 <div class="kv"><div>Firmware version</div><div id="fwVer">--</div><div>Built</div><div id="fwNow">--</div></div>
 <label>Firmware file (.bin)</label><input id="fwFile" type="file" accept=".bin,application/octet-stream" style="width:100%">
 <div class="row"><button class="b go" id="fwUp">Install</button></div>
 <progress id="fwProg" max="100" value="0" style="width:100%;display:none"></progress>
 <div class="msg" id="fwMsg"></div>
 <div class="note">Use <b>vfd-controller-update.bin</b> from the newest GitHub firmware release (v0.5, v0.6 ...), or <b>esp32-firmware/build/vfd_controller.ino.bin</b> after <code>make</code>. The motor must be stopped. The new firmware is checked before it is used, so a failed or interrupted upload leaves the current one running. The token, WiFi, drive choice and settings are kept. The controller restarts afterwards; the drive may then show a communication fault (E-15) from the restart: press FAULT RESET.</div>
</div>
<div class="card">
 <h2>Controller WiFi</h2>
 <div class="kv" id="wifiNow"></div>
 <label>Mode</label>
 <div class="row" style="margin:0">
  <label style="display:flex;align-items:center;gap:6px;margin:0;color:var(--text)"><input type="radio" name="wmode" value="hotspot"> Hotspot</label>
  <label style="display:flex;align-items:center;gap:6px;margin:0;color:var(--text)"><input type="radio" name="wmode" value="client"> Join a network</label>
  <label style="display:flex;align-items:center;gap:6px;margin:0;color:var(--text)"><input type="radio" name="wmode" value="both"> Both</label>
 </div>
 <div id="wAp">
  <label>Hotspot address</label><input id="wApIp" autocomplete="off" placeholder="192.168.50.1" style="width:100%">
  <label>Hotspot password</label><input id="wApPass" type="password" autocomplete="off" placeholder="leave empty to keep the current one" style="width:100%">
 </div>
 <div id="wClient">
  <label>Network name (SSID)</label>
  <div class="row" style="margin:0"><input id="wSsid" list="wList" autocomplete="off" style="flex:3"><button class="b jog" id="wScan" style="flex:1">Scan</button></div>
  <datalist id="wList"></datalist>
  <label>Password</label><input id="wPass" type="password" autocomplete="off" placeholder="leave empty to keep the saved one">
 </div>
 <div class="row"><button class="b go" id="wSave">Save and restart WiFi</button></div>
 <div class="msg" id="wMsg"></div>
 <div class="note">Both: the hotspot stays up while the controller is also on your network, so the hotspot address always works.
 Pick a hotspot address outside your network's range (if your network is 192.168.4.x, don't use 192.168.4.1).
 Changing WiFi restarts the controller and drops every connection; it is refused while the motor runs.
 If it can't join the network within 20 s it starts its hotspot as well, so you can fix the settings.
 Holding the board's BOOT button for 5 s (then letting go) also switches back to the hotspot.</div>
</div></div></section>
</main>
<div id="warnbar"><b>⚠ <span id="warnCount"></span></b> — tap for details<ul id="warnlist"></ul></div>

<script>
const $=id=>document.getElementById(id);
// Labels for monitor values; replaced by the drive file's monitor list (GET /api/drive) on connect.
let LABELS={output_frequency:["Output frequency","Hz",2],comm_setpoint_pct:["Setpoint","%",2],bus_voltage:["DC bus voltage","V",1],output_voltage:["Output voltage","V",0],output_current:["Output current","A",2],output_power:["Output power","kW",1],output_torque:["Output torque","%",1],running_speed:["Speed","rpm",0],di_flags:["Input flags","",0],do_flags:["Output flags","",0],ai1_voltage:["AI1 / VI","V",2],ai2_voltage:["AI2 / CI","V",2]};
let token="",st={},lim=60,lastOk=0,busy=false,synced=false;
try{token=localStorage.getItem("vfdToken")||""}catch(e){}
$("token").value=token;

async function api(method,path,body,raw){
  const r=await fetch(path,{method,headers:{"Authorization":"Bearer "+token,"Content-Type":"application/json"},body:raw!==undefined?raw:body?JSON.stringify(body):undefined});
  let j={};try{j=await r.json()}catch(e){}
  if(!r.ok){const e=new Error(j.error||("HTTP "+r.status));e.setup=!!j.setup_required;throw e}
  return j;
}
async function fwNow(){try{const m=await api("GET","/api/meta");$("fwVer").textContent=m.firmware_version||"(older firmware: no version)";$("fwNow").textContent=m.firmware_built?m.firmware_built+(/^\d+\.\d+ \(/.test(m.firmware_version||"")?" UTC":""):"--"}catch(e){}}
$("fwUp").onclick=()=>{
  const f=$("fwFile").files[0];
  if(!f)return say("fwMsg","Choose the firmware file first",true);
  if(f.size<65536||f.size>9437184)return say("fwMsg","That doesn't look like the controller firmware ("+f.size+" bytes)",true);
  const fd=new FormData();fd.append("firmware",f,f.name);
  const x=new XMLHttpRequest();x.open("POST","/api/firmware");x.setRequestHeader("Authorization","Bearer "+token);
  $("fwProg").style.display="block";$("fwProg").value=0;$("fwUp").disabled=true;say("fwMsg","Uploading...");
  x.upload.onprogress=e=>{if(e.lengthComputable)$("fwProg").value=100*e.loaded/e.total};
  x.onload=()=>{let j={};try{j=JSON.parse(x.responseText)}catch(e){}
    $("fwUp").disabled=false;
    if(x.status===200){$("fwProg").value=100;say("fwMsg",j.message||"Installed; restarting");setTimeout(fwNow,15000)}
    else{$("fwProg").style.display="none";say("fwMsg","Not installed: "+(j.error||("HTTP "+x.status)),true)}};
  x.onerror=()=>{$("fwUp").disabled=false;$("fwProg").style.display="none";say("fwMsg","Upload failed (connection lost). The current firmware is still running.",true)};
  x.send(fd);
};
function say(id,t,bad){const e=$(id);e.textContent=t;e.className="msg"+(bad?" err":"")}

// tabs
document.querySelectorAll("nav button").forEach(b=>b.onclick=()=>{
  document.querySelectorAll("nav button,section").forEach(x=>x.classList.remove("on"));
  b.classList.add("on");$(b.dataset.t).classList.add("on");
});

// log viewer: only polls while the Log tab is open
let logNext=0,logPaused=false,logTimer=null;
function esc(x){return String(x).replace(/&/g,"&amp;").replace(/</g,"&lt;")}
async function pollLog(){
  logTimer=null;
  if(!$("log").classList.contains("on")||!token)return;
  let more=false;
  if(!logPaused){
    try{
      const j=await api("GET","/api/log?since="+logNext);
      if(j.next<logNext)logNext=0;
      const box=$("logBox");
      for(const l of j.lines){
        const cls=/FAILED|lost|stopping|ERROR|FAILED/.test(l.s)?"f":/ -> OK/.test(l.s)?"ok":"";
        box.insertAdjacentHTML("beforeend",'<div class="'+cls+'"><span class="t">['+l.t+'s]</span> '+esc(l.s)+"</div>");
      }
      while(box.childElementCount>500)box.firstElementChild.remove();
      if(j.lines.length&&$("logFollow").checked)box.scrollTop=box.scrollHeight;
      logNext=j.next;more=j.more;
    }catch(e){}
  }
  logTimer=setTimeout(pollLog,more?100:1000);
}
$("logPause").onclick=()=>{logPaused=!logPaused;$("logPause").textContent=logPaused?"Resume":"Pause"};
$("logClear").onclick=()=>{$("logBox").innerHTML=""};
// Copy / save the log as text (e.g. to paste into a message). navigator.clipboard needs https, which
// the controller doesn't have, so fall back to a hidden textarea.
function logText(){return [...$("logBox").children].map(d=>d.textContent).join("\n")}
$("logCopy").onclick=()=>{const t=logText();const done=()=>{$("logCopy").textContent="Copied";setTimeout(()=>$("logCopy").textContent="Copy",1500)};
  const old=()=>{const a=document.createElement("textarea");a.value=t;a.style.position="fixed";a.style.opacity="0";document.body.appendChild(a);a.select();
    try{document.execCommand("copy");done()}catch(e){}a.remove()};
  if(navigator.clipboard&&window.isSecureContext)navigator.clipboard.writeText(t).then(done,old);else old()};
$("logSave").onclick=()=>{const u=URL.createObjectURL(new Blob([logText()+"\n"],{type:"text/plain"}));
  const a=document.createElement("a");a.href=u;a.download="vfd-log.txt";document.body.appendChild(a);a.click();a.remove();setTimeout(()=>URL.revokeObjectURL(u),1000)};
document.querySelector('nav button[data-t="log"]').addEventListener("click",()=>{if(!logTimer)pollLog()});

// status polling
function fmt(k,v){const l=LABELS[k];return l?v.toFixed(l[2])+(l[1]?" "+l[1]:""):String(v)}
async function poll(){
  if(!token){
    // A new controller has no token yet: offer the first-time setup instead.
    try{const su=await api("GET","/api/setup");if(su.setup_required){showFirstRun();return}}catch(e){}
    $("conn").className="dot bad";setWarn(["Enter the API token on the Setup tab."]);return}
  try{
    st=await api("GET","/api/status");lastOk=Date.now();
    if(!synced){
      try{const dv=await api("GET","/api/drive");DRV=dv;dRender();
        if(((dv.parameters||{}).rules||[]).some(x=>"ram_base" in x||"persist_function" in x))$("pPersistRow").style.display="flex";if(dv.monitor){LABELS={};for(const m of dv.monitor)if(!m.bits)LABELS[m.key]=[m.label||m.key,m.unit||"",m.decimals??2];$("drvName").textContent=dv.name||""}
        if(dv.parameters&&dv.parameters.example){$("pCode").placeholder=dv.parameters.example}}catch(e){}
      try{const s=await api("GET","/api/settings");if(s.rpm)RPM=s.rpm;hbShow(s);if(s.last_hz!=null){lim=s.freq_limit||lim;setT(s.last_hz);say("hzMsg","Loaded the saved frequency: "+(+s.last_hz).toFixed(1)+" Hz")}}catch(e){}
      synced=true;
    }
    render()}
  catch(e){synced=false;$("conn").className="dot bad";
    if(e.setup){showFirstRun();return}
    setWarn(["No connection to the controller: "+e.message])}
}
function render(){
  $("conn").className="dot "+(st.online?"ok":"bad");
  const run=st.run_status||"--";
  const jog=!!st.jogging;
  const txt=!st.online?"DRIVE OFFLINE":st.fault_active?"FAULT":run==="running_forward"?(jog?"JOGGING FWD":"RUN FWD"):run==="running_reverse"?(jog?"JOGGING REV":"RUN REV"):run.startsWith("running")?(jog?"JOGGING":"RUNNING"):"STOPPED";
  $("hdr").textContent=txt;$("runState").textContent=txt;
  $("outHz").textContent=st.output_frequency!=null?st.output_frequency.toFixed(2):"--";
  $("outA").textContent=st.output_current!=null?st.output_current.toFixed(2)+" A":"--";
  $("outV").textContent=st.output_voltage!=null?st.output_voltage.toFixed(0)+" V":"--";
  if(st.rpm)RPM=st.rpm;
  $("rpm").textContent=st.motor_rpm!=null?st.motor_rpm+" rpm":st.running_speed!=null?st.running_speed.toFixed(0)+" rpm":"--";
  rpmRender();
  lim=st.freq_limit||60;$("lim").textContent=lim;
  $("ownerMsg").textContent=st.run_owner?(st.run_owner===st.you?"This device is running the motor.":"Motor started from "+st.run_owner+". Only that device keeps it running; STOP works from here."):"";
  const rows=[];
  for(const k in LABELS){if(typeof st[k]==="number")rows.push([LABELS[k][0],fmt(k,st[k])])}
  rows.push(["Run status",run],["Fault",st.fault_text||"--"],["Max frequency (drive)",st.max_frequency!=null?st.max_frequency+" Hz":"--"],["Heartbeat age",(st.heartbeat_age_s??0).toFixed(1)+" s"],["WiFi",st.wifi_mode+(st.wifi_clients!=null?" ("+st.wifi_clients+" clients)":"")],["Uptime",st.uptime_s+" s"]);
  for(const k of ["di","do"])if(st[k]&&typeof st[k]==="object")rows.push([k==="di"?"Inputs":"Outputs",Object.keys(st[k]).filter(b=>st[k][b]).join(" ")||"none"]);
  $("monList").innerHTML=rows.map(r=>"<div>"+r[0]+"</div><div>"+String(r[1]).replace(/</g,"&lt;")+"</div>").join("");
  const w=[];
  if(!st.online)w.push("Drive not responding: "+(st.error||"check RS-485 wiring and P3 settings."));
  if(st.stop_reason){w.push("Motor shut down: "+st.stop_reason);
    // pop up once per shutdown nobody asked for; it stays in the warnings until the next run
    const k=st.stop_seq+":"+st.stop_reason;
    if(k!==stopSeen){stopSeen=k;$("stopTxt").textContent=st.stop_reason+(st.stop_age_s>=60?" ("+Math.floor(st.stop_age_s/60)+" min ago)":"");if(!$("stopDlg").open)try{$("stopDlg").showModal()}catch(e){}}}
  else if(st.watchdog_tripped)w.push("The drive was stopped because the controller lost heartbeats.");
  if(st.fault_active)w.push("Drive fault: "+st.fault_text+". "+(st.fault_hint||"Fix the cause, then press FAULT RESET."));
  if(st.max_frequency>0&&st.max_frequency+0.01<lim)w.push("The drive's maximum frequency is "+st.max_frequency+" Hz, so it will not go above that.");
  setWarn(w);
}
function setWarn(w){
  $("warnbar").style.display=w.length?"block":"none";
  $("warnCount").textContent=w.length+" warning"+(w.length>1?"s":"");
  $("warnlist").innerHTML=w.map(x=>"<li>"+x.replace(/</g,"&lt;")+"</li>").join("");
}
$("warnbar").onclick=()=>{const l=$("warnlist");l.style.display=l.style.display==="block"?"none":"block"};

// heartbeat (dead-man): the controller stops the motor if these stop
setInterval(()=>{if(token&&!document.hidden)api("POST","/api/heartbeat").catch(()=>{})},500);
let stopSeen="";
setInterval(poll,700);poll();

// commands
async function cmd(c){
  try{await api("POST","/api/command",{command:c});say("cmdMsg","Sent: "+c.replace("_"," "))}
  catch(e){say("cmdMsg",c+": "+e.message,true)}
}
document.querySelectorAll("[data-cmd]").forEach(b=>b.onclick=()=>cmd(b.dataset.cmd));
document.querySelectorAll("[data-jog]").forEach(b=>{
  let down=false;
  const start=e=>{e.preventDefault();if(down)return;down=true;b.classList.add("held");b.setPointerCapture&&e.pointerId!=null&&b.setPointerCapture(e.pointerId);cmd(b.dataset.jog)};
  const end=()=>{if(!down)return;down=false;b.classList.remove("held");cmd("stop")};
  b.addEventListener("pointerdown",start);
  ["pointerup","pointercancel","lostpointercapture"].forEach(t=>b.addEventListener(t,end));
  b.addEventListener("contextmenu",e=>e.preventDefault());
});
window.addEventListener("blur",()=>document.querySelectorAll("[data-jog].held").forEach(b=>b.dispatchEvent(new Event("pointercancel"))));

// frequency: arrows change the target (hold to repeat), sent when released
function clampHz(v){return Math.min(lim,Math.max(0,Math.round(v*10)/10))}
function getT(){const v=parseFloat($("target").value);return isNaN(v)?0:v}
function setT(v){$("target").value=clampHz(v).toFixed(1);rpmRender()}

// speed display: motor rpm follows the output frequency; spindle rpm = dial reading x Hz / motor Hz
let RPM={motor_rpm:1710,motor_hz:60,spindle_rpm:0,spindle_note:""};
function rpmRender(){
  const sp=RPM.spindle_rpm>0;
  $("spRpm").textContent=!st.online?"--":sp?(st.spindle_rpm??0):(st.motor_rpm??"--");
  $("spUnit").textContent=sp?"rpm spindle":"rpm motor";
  $("spSrc").textContent=sp?"Dial "+Math.round(RPM.spindle_rpm)+" rpm at "+(+RPM.motor_hz)+" Hz"+(RPM.spindle_note?" ("+RPM.spindle_note+")":""):"Tap to enter the speed dial reading for spindle rpm";
  const hz=getT(),m=Math.round(hz*RPM.motor_rpm/RPM.motor_hz);
  $("tgtRpm").textContent=hz>0?(sp?"≈ "+Math.round(hz*RPM.spindle_rpm/RPM.motor_hz)+" rpm spindle, ":"≈ ")+m+" rpm motor":"";
}
function spOpen(){
  $("spDial").value=RPM.spindle_rpm>0?Math.round(RPM.spindle_rpm):"";$("spNote").value=RPM.spindle_note||"";
  $("spMr").value=Math.round(RPM.motor_rpm);$("spMh").value=+RPM.motor_hz;
  document.querySelectorAll(".spHz").forEach(e=>e.textContent=+RPM.motor_hz);say("spMsg","");$("spDlg").showModal();
}
function hbShow(s){if(s.heartbeat_timeout_s==null)return;$("hbTo").value=+s.heartbeat_timeout_s;document.querySelectorAll(".hbS").forEach(e=>e.textContent=+s.heartbeat_timeout_s);if(s.heartbeat_timeout_default_s!=null)$("hbDef").textContent=+s.heartbeat_timeout_default_s}
$("hbSave").onclick=async()=>{
  const v=parseFloat($("hbTo").value.replace(",","."));
  if(!(v>=1&&v<=10))return say("hbMsg","Enter 1 to 10 seconds",true);
  try{const r=await api("PUT","/api/settings",{heartbeat_timeout_s:v});hbShow(r);say("hbMsg","Saved: "+r.heartbeat_timeout_s+" s")}catch(e){say("hbMsg",e.message,true)}
};
$("spBox").onclick=spOpen;$("spEditBtn").onclick=spOpen;
$("spSave").onclick=async()=>{
  const n=v=>{const x=parseFloat(String(v).replace(",","."));return isNaN(x)?NaN:x};
  const b={spindle_rpm:$("spDial").value.trim()===""?0:n($("spDial").value),spindle_note:$("spNote").value.trim(),motor_rpm:n($("spMr").value),motor_hz:n($("spMh").value)};
  if([b.spindle_rpm,b.motor_rpm,b.motor_hz].some(isNaN))return say("spMsg","Numbers only",true);
  try{const r=await api("PUT","/api/settings",b);RPM=r.rpm;rpmRender();$("spDlg").close()}catch(e){say("spMsg",e.message,true)}
};
$("target").addEventListener("input",rpmRender);
async function sendHz(){
  const hz=clampHz(getT());setT(hz);
  try{await api("POST","/api/frequency",{hz});say("hzMsg","Set to "+hz.toFixed(1)+" Hz (saved on the controller)")}
  catch(e){say("hzMsg",e.message,true)}
}
document.querySelectorAll("[data-step]").forEach(b=>{
  let t=null,r=null;const step=parseFloat(b.dataset.step);
  const stop=()=>{if(t===null&&r===null)return;clearTimeout(t);clearInterval(r);t=r=null;b.classList.remove("held");sendHz()};
  b.addEventListener("pointerdown",e=>{e.preventDefault();b.classList.add("held");setT(getT()+step);t=setTimeout(()=>{r=setInterval(()=>setT(getT()+step),120)},400)});
  ["pointerup","pointercancel","pointerleave"].forEach(x=>b.addEventListener(x,stop));
});
$("sendHz").onclick=sendHz;
$("target").addEventListener("keydown",e=>{if(e.key==="Enter")sendHz()});

// drive settings (from the drive file's "settings" list, like the app's Drive settings page)
let DRV=null,dVals={},dErrs={},dReading=false,dLoadedOnce=false;
const running=()=>(st.run_status||"").startsWith("running");
function dParams(){return DRV&&DRV.settings?DRV.settings.flatMap(g=>g.params||[]):[]}
function dOpts(p){const o=p.options;if(!o)return null;return Array.isArray(o)?o:(DRV.option_sets&&DRV.option_sets[o])||null}
function dRec(p){
  const rf=p.recommended_from;
  if(rf){const src=dVals[rf.param];if(src==null||src<=0)return null;let v=Math.round(src*(rf.factor??1));
    if(rf.min!=null)v=Math.max(v,rf.min);if(rf.max!=null)v=Math.min(v,rf.max);return v}
  return p.recommended??null}
// Value as the keypad shows it. hex_digits: each digit is a separate setting and the drive stores
// the digits as hex (keypad 133 = register 0x133 = 307).
function dShown(p,raw){const d=p.decimals||0;
  return p.hex_digits?raw.toString(16).toUpperCase().padStart(p.hex_digits,"0"):(raw/Math.pow(10,d)).toFixed(d)}
function dFmt(p,raw){
  if(raw==null)return"--";
  const o=dOpts(p);if(o){const f=o.find(x=>x.value===raw);return dShown(p,raw)+" = "+(f?f.label:"?")}
  return dShown(p,raw)+(p.unit?" "+p.unit:"")}
function dRender(){
  if(!DRV)return;
  $("dName").textContent=DRV.name||"";$("dFoot").textContent=DRV.settings_footer||"";
  const L=$("dList");L.innerHTML="";
  if(!DRV.settings||!DRV.settings.length){L.innerHTML='<p class="note">The drive file has no settings list. Use the Params tab.</p>';return}
  for(const g of DRV.settings){
    const G=document.createElement("div");G.className="dgroup";
    G.innerHTML="<h3>"+esc(g.title||"")+"</h3>"+(g.note?'<div class="gn">'+esc(g.note)+"</div>":"");
    for(const p of g.params||[]){
      const raw=dVals[p.code],rec=dRec(p),err=dErrs[p.code];
      const R=document.createElement("div");
      R.className="drow"+(p.locked?" lock":"")+(err?" bad":"")+(raw!=null&&rec!=null&&raw!==rec?" diff":"");
      R.innerHTML='<span class="c">'+esc(p.code)+"</span><span>"+esc(p.name||p.code)+(p.locked?" 🔒":"")+'</span><span class="v">'+
        (err?esc(err):esc(dFmt(p,raw)))+"</span>"+
        (rec!=null||p.note?'<span class="r">'+(rec!=null?"Recommended "+esc(dFmt(p,rec)):"")+(rec!=null&&p.note?" · ":"")+esc(p.note||"")+"</span>":"");
      if(!p.locked)R.onclick=()=>dOpen(p);
      G.appendChild(R);
    }
    L.appendChild(G);
  }
}
async function dReadAll(){
  if(dReading||!DRV)return;
  dReading=true;$("dRead").disabled=true;$("dRead").textContent="Reading…";say("dMsg","");
  const codes=dParams().map(p=>p.code);let note="";
  try{
    // 6 at a time: the controller answers nothing else while it reads
    for(let i=0;i<codes.length;i+=6){
      const j=await api("POST","/api/params/read",{codes:codes.slice(i,i+6)});
      Object.assign(dVals,j.values||{});
      for(const k in j.values||{})delete dErrs[k];
      Object.assign(dErrs,j.errors||{});
      dRender();
      if(j.stopped_early){note="The drive stopped answering part-way through. Check the RS-485 link and read again.";break}
    }
  }catch(e){note="Read failed: "+e.message}
  dReading=false;$("dRead").disabled=false;$("dRead").textContent="Read again";
  say("dMsg",note||("Read at "+new Date().toLocaleTimeString()),!!note);
}
$("dRead").onclick=dReadAll;
document.querySelector('nav button[data-t="drv"]').addEventListener("click",()=>dReadAll());
let dCur=null;
function dOpen(p){
  dCur=p;const raw=dVals[p.code],rec=dRec(p),o=dOpts(p),d=p.decimals||0;
  $("eTitle").textContent=p.code+"  "+(p.name||"");$("eNote").textContent=p.note||"";
  $("eCur").textContent="In the drive: "+dFmt(p,raw)+(rec!=null?"   ·   Recommended: "+dFmt(p,rec):"");
  if(o){$("eIn").innerHTML='<select id="eVal">'+o.map(x=>'<option value="'+x.value+'">'+dShown(p,x.value)+" = "+esc(x.label)+"</option>").join("")+"</select>";
    if(raw!=null)$("eVal").value=raw}
  else{$("eIn").innerHTML='<input id="eVal" inputmode="decimal">';$("eVal").value=raw!=null?dShown(p,raw):"";
    $("eLab").textContent="New value"+(p.unit?" ("+p.unit+")":"")+(p.min!=null||p.max!=null?", "+dFmt({decimals:d},p.min??0)+" to "+dFmt({decimals:d},p.max??65535):"")}
  if(o)$("eLab").textContent="New value";
  $("eRec").style.display=rec!=null?"":"none";
  say("eMsg",running()?"The motor is running. Stop it to change settings.":"",running());
  $("eWrite").disabled=running();
  $("dEdit").showModal();
}
$("eRec").onclick=()=>{const p=dCur,rec=dRec(p);$("eVal").value=dOpts(p)?rec:dShown(p,rec)};
$("eWrite").onclick=async()=>{
  const p=dCur,d=p.decimals||0;let raw;
  if(dOpts(p))raw=parseInt($("eVal").value,10);
  else if(p.hex_digits){const h=$("eVal").value.trim();
    if(!new RegExp("^[0-9A-Fa-f]{1,"+p.hex_digits+"}$").test(h)){say("eMsg","Enter up to "+p.hex_digits+" digits, as on the keypad",true);return}
    raw=parseInt(h,16)}
  else{const f=parseFloat($("eVal").value);if(isNaN(f)){say("eMsg","Enter a number",true);return}raw=Math.round(f*Math.pow(10,d))}
  if(!dOpts(p)&&((p.min!=null&&raw<p.min)||(p.max!=null&&raw>p.max))){say("eMsg","Out of range",true);return}
  if(running()){say("eMsg","Stop the motor first",true);return}
  $("eWrite").disabled=true;say("eMsg","Writing…");
  try{
    await api("PUT","/api/param/"+encodeURIComponent(p.code),{value:raw,persist:true});
    // read it back so the page shows what the drive really holds
    const j=await api("GET","/api/param/"+encodeURIComponent(p.code));
    dVals[p.code]=j.value;delete dErrs[p.code];dRender();
    if(j.value===raw){$("dEdit").close();say("dMsg","Wrote "+p.code+" = "+dFmt(p,raw))}
    else say("eMsg","Written, but the drive reads back "+dFmt(p,j.value)+": it may have refused or limited the value.",true);
  }catch(e){say("eMsg","Write failed: "+e.message,true)}
  $("eWrite").disabled=false;
};

// parameters
$("pRead").onclick=async()=>{
  const c=$("pCode").value.trim();if(!c)return;
  try{const j=await api("GET","/api/param/"+encodeURIComponent(c));$("pVal").value=j.value;say("pMsg",j.code+" = "+j.value)}
  catch(e){say("pMsg",e.message,true)}
};
$("pWrite").onclick=async()=>{
  const c=$("pCode").value.trim(),v=parseInt($("pVal").value,10);
  if(!c||isNaN(v)){say("pMsg","Enter a code and a whole-number value",true);return}
  if(!confirm("Write "+v+" to "+c+"?"))return;
  try{await api("PUT","/api/param/"+encodeURIComponent(c),{value:v,persist:$("pPersist").checked});say("pMsg","Wrote "+c+" = "+v)}
  catch(e){say("pMsg",e.message,true)}
};

// controller WiFi
let wInfo=null;
function wShow(){
  const m=(document.querySelector('input[name=wmode]:checked')||{}).value;
  $("wClient").style.display=(m==="client"||m==="both")?"block":"none";
  $("wAp").style.display=(m==="hotspot"||m==="both")?"block":"none";
}
document.querySelectorAll('input[name=wmode]').forEach(x=>x.onchange=wShow);
async function loadWifi(){
  if(!token)return;
  try{
    const w=await api("GET","/api/wifi");wInfo=w;
    const rows=[["Saved mode",w.mode==="client"?"Join "+w.ssid:w.mode==="both"?"Hotspot + "+w.ssid:"Hotspot"],
      ["Hotspot",w.hotspot_active?(w.hotspot_ssid+" at "+w.hotspot_ip):"off"],
      ["Network",w.connected?(w.ip+" ("+w.rssi_dbm+" dBm)"):"not joined"],
      ["Name on the network",w.hostname+":"+w.port]];
    if(w.fallback)rows.push(["Note","could not join "+w.ssid+"; hotspot is on"]);
    if(w.hotspot_password_is_default)rows.push(["Hotspot password","still the starting one: change it below"]);
    $("wifiNow").innerHTML=rows.map(r=>"<div>"+r[0]+"</div><div>"+r[1]+"</div>").join("");
    const rb=document.querySelector('input[name=wmode][value="'+w.mode+'"]');if(rb)rb.checked=true;
    if(!$("wSsid").value)$("wSsid").value=w.ssid||"";
    if(!$("wApIp").value)$("wApIp").value=w.hotspot_ip_setting||"192.168.50.1";
    $("wPass").placeholder=w.has_password?"leave empty to keep the saved one":"empty = open network";
    wShow();
  }catch(e){say("wMsg",e.message,true)}
}
$("wScan").onclick=async()=>{
  say("wMsg","Scanning (a few seconds)...");
  try{const j=await api("GET","/api/wifi/scan");
    $("wList").innerHTML=j.networks.map(n=>'<option value="'+n.ssid.replace(/"/g,"&quot;")+'">'+n.rssi_dbm+" dBm"+(n.secure?"":" open")+"</option>").join("");
    say("wMsg",j.networks.length+" networks found: tap the name box to pick one");
  }catch(e){say("wMsg",e.message,true)}
};
$("wSave").onclick=async()=>{
  const m=(document.querySelector('input[name=wmode]:checked')||{}).value;
  if(!m){say("wMsg","Choose a mode",true);return}
  const body={mode:m};
  if(m!=="hotspot"){body.ssid=$("wSsid").value.trim();if(!body.ssid){say("wMsg","Enter the network name",true);return}
    if($("wPass").value)body.password=$("wPass").value;}
  if(m!=="client"){body.hotspot_ip=$("wApIp").value.trim();
    if($("wApPass").value){if($("wApPass").value.length<8||$("wApPass").value.length>63){say("wMsg","The hotspot password must be 8-63 characters",true);return}body.hotspot_password=$("wApPass").value}
    if(!/^\d{1,3}(\.\d{1,3}){3}$/.test(body.hotspot_ip)){say("wMsg","Enter the hotspot address, e.g. 192.168.50.1",true);return}}
  const where=m==="client"?"join "+body.ssid:m==="both"?"start its hotspot at "+body.hotspot_ip+" and join "+body.ssid:"start its own hotspot at "+body.hotspot_ip;
  if(!confirm("The controller will restart and "+where+". This page will lose its connection. Continue?"))return;
  try{const j=await api("PUT","/api/wifi",body);say("wMsg",j.message);$("wPass").value="";$("wApPass").value=""}
  catch(e){say("wMsg",e.message,true)}
};
document.querySelector('nav button[data-t="set"]').addEventListener("click",()=>{loadWifi();loadDrives();fwNow()});

// setup
$("saveTok").onclick=()=>{token=$("token").value.trim();synced=false;try{localStorage.setItem("vfdToken",token)}catch(e){}say("setMsg","Saved");poll();loadWifi();loadDrives()};
$("chgTok").onclick=async()=>{
  const t=$("token").value.trim();
  if(t===token){say("setMsg","Type the new token in the box first",true);return}
  try{await api("PUT","/api/auth",{token:t});token=t;try{localStorage.setItem("vfdToken",token)}catch(e){}
    say("setMsg","The controller's token is now the one above. Other devices need it too.")}
  catch(e){say("setMsg",e.message,true)}
};

// first-time setup (controller without a token)
function newToken(){const a=new Uint8Array(12);crypto.getRandomValues(a);return Array.from(a,b=>"abcdefghjkmnpqrstuvwxyz23456789"[b%31]).join("")}
function showFirstRun(){
  if($("firstRun").style.display!=="block"){$("frTok").value=newToken();$("firstRun").style.display="block"}
  document.querySelector('nav button[data-t="set"]').click();
  $("conn").className="dot bad";setWarn(["New controller: finish the first-time setup on the Setup tab."]);
}
$("frGen").onclick=()=>{$("frTok").value=newToken()};
$("frSave").onclick=async()=>{
  const t=$("frTok").value.trim(),pw=$("frPass").value;
  try{const j=await api("POST","/api/setup",{token:t,hotspot_password:pw});
    token=t;try{localStorage.setItem("vfdToken",token)}catch(e){}$("token").value=token;
    $("firstRun").style.display="none";
    say("setMsg",j.restart_in_s?"Set up. The hotspot is restarting with the new password: rejoin it, then reload this page.":"Set up. Keep a note of the token.");
    synced=false;poll();loadWifi();loadDrives()}
  catch(e){say("frMsg",e.message,true)}
};

// drive choice and uploads
let DRVS=null;
async function loadDrives(){
  if(!token)return;
  try{DRVS=await api("GET","/api/drives")}catch(e){say("drvMsg",e.message,true);return}
  const now=[["Running",DRVS.error?"none: "+DRVS.error:(DRVS.active_name||DRVS.active)],["Modbus address",DRVS.address+(DRVS.address_setting?" (set here)":" (from the drive file)")]];
  $("drvNow").innerHTML=now.map(r=>"<div>"+r[0]+"</div><div>"+esc(String(r[1]))+"</div>").join("");
  $("drvSel").innerHTML=DRVS.drives.map(d=>'<option value="'+esc(d.id)+'">'+esc(d.name)+(d.source==="uploaded"?" (uploaded)":"")+"</option>").join("");
  $("drvSel").value=DRVS.selected;$("drvAddr").value=DRVS.address_setting;
  $("drvUp").disabled=$("drvFile").disabled=!DRVS.uploads;
}
$("drvUse").onclick=async()=>{
  const id=$("drvSel").value,a=parseInt($("drvAddr").value||"0",10);
  if(!confirm("Restart the controller with this drive?"))return;
  try{const j=await api("PUT","/api/drive/select",{id,address:a});say("drvMsg",j.message||"Restarting");synced=false;setTimeout(()=>{loadDrives();poll()},8000)}
  catch(e){say("drvMsg",e.message,true)}
};
$("drvDel").onclick=async()=>{
  const id=$("drvSel").value,d=(DRVS&&DRVS.drives||[]).find(x=>x.id===id);
  if(!d||d.source!=="uploaded"){say("drvMsg","Only uploaded drive files can be deleted",true);return}
  if(!confirm("Delete the uploaded drive file "+id+"?"))return;
  try{await api("DELETE","/api/drive/"+encodeURIComponent(id));say("drvMsg","Deleted");loadDrives()}catch(e){say("drvMsg",e.message,true)}
};
$("drvUp").onclick=async()=>{
  const f=$("drvFile").files[0];if(!f){say("drvMsg","Choose a .json file first",true);return}
  if(f.size>48*1024){say("drvMsg","That file is larger than 48 KB",true);return}
  const text=await f.text();
  try{JSON.parse(text)}catch(e){say("drvMsg","Not a JSON file: "+e.message,true);return}
  try{const j=await api("POST","/api/drive/upload",null,text);
    say("drvMsg","Uploaded "+j.name+" ("+j.id+")."+(j.active?" It is the chosen drive: press Use this drive to restart with the new file.":" Pick it above and press Use this drive."));
    await loadDrives();$("drvSel").value=j.id}
  catch(e){say("drvMsg",e.message,true)}
};
if(!token)document.querySelector('nav button[data-t="set"]').click();
</script>
</body></html>)WEBUI";

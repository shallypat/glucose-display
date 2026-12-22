#pragma once
// Web page and Wi-Fi setup for the photo display.
// Same Wi-Fi setup as the glucose displays: open hotspot -> pick a network -> restart and join.
// Served in front of ESPHome's captive portal: it answers "/" (and every page while the setup
// hotspot is up, so phones open it automatically), while the captive portal still supplies the
// hotspot's Wi-Fi scan list (/config.json). On the home network the same page adds, positions,
// orders and removes photos (stored by photo_store.h) and has the slideshow settings.
// Photos can't be seen or changed over the setup hotspot, because it has no password.

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>

#include <esp_wifi.h>

#include "esphome/core/application.h"
#include "esphome/core/hal.h"
#include "esphome/core/log.h"
#include "esphome/core/preferences.h"
#include "esphome/core/string_ref.h"
#include "esphome/components/web_server_base/web_server_base.h"
#include "esphome/components/wifi/wifi_component.h"
#include "photo_store.h"

namespace photo_setup {

// Values handed between the web server task and the main loop
struct Shared {
  std::mutex lock;
  // New Wi-Fi network from the page
  bool pending = false;
  std::string ssid, psk;
  // Snapshot for the page, refreshed by the main loop
  std::string wifi;
  std::vector<std::string> nets;
  std::vector<std::string> forget;
  // Wi-Fi scan for the page while on the home network (the captive portal's list only
  // exists while the setup hotspot is up)
  struct ScanAp {
    std::string ssid;
    int rssi;
    bool lock;
  };
  bool scan_req = false;
  bool scan_busy = false;
  uint32_t scan_done_ms = 0;
  std::vector<ScanAp> scan_aps;
  // Device section: firmware version, last update-check result, restart option
  std::string fw_ver, fw_status;
  bool fw_busy = false;
  bool fw_req = false;
  bool auto_reboot = false;
  bool ar_pending = false;
  bool ar_value = false;
};

inline Shared &shared() {
  static Shared s;
  return s;
}

inline void json_str(std::string &out, const std::string &v) {
  out += '"';
  for (char c : v) {
    switch (c) {
      case '"': out += "\\\""; break;
      case '\\': out += "\\\\"; break;
      case '\n': out += "\\n"; break;
      case '\t': out += "\\t"; break;
      case '\r': break;
      default:
        if ((unsigned char) c < 0x20) {
          char b[8];
          snprintf(b, sizeof(b), "\\u%04x", (unsigned) (unsigned char) c);
          out += b;
        } else {
          out += c;
        }
    }
  }
  out += '"';
}

inline const char SETUP_PAGE[] = R"HTML(<!DOCTYPE html>
<html lang="en"><head><meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>Photo Display</title>
<style>
:root{color-scheme:light dark;--bg:#f2f2f7;--card:#fff;--fg:#111;--mut:#6b6b70;--line:#c7c7cc;--acc:#0a7aff;--ok:#1f9d55;--bad:#d92d20}
@media (prefers-color-scheme:dark){:root{--bg:#000;--card:#1c1c1e;--fg:#f2f2f7;--mut:#a1a1a6;--line:#48484a;--acc:#0a84ff;--ok:#32d74b;--bad:#ff453a}}
*{box-sizing:border-box}
body{margin:0;background:var(--bg);color:var(--fg);font:17px/1.4 -apple-system,system-ui,"Segoe UI",Roboto,sans-serif;padding:16px 16px 48px}
main{max-width:480px;margin:0 auto}
h1{font-size:26px;margin:8px 0 4px}
.sub{color:var(--mut);margin:0 0 16px}
.card{background:var(--card);border-radius:14px;padding:16px;margin:0 0 16px}
h2{font-size:19px;margin:0 0 4px}
label{display:block;font-weight:600;margin:16px 0 6px}
input,select{display:block;width:100%;font-size:17px;padding:12px;border:1px solid var(--line);border-radius:10px;background:var(--card);color:var(--fg);-webkit-appearance:none;appearance:none}
select{background-image:linear-gradient(45deg,transparent 50%,var(--mut) 50%),linear-gradient(135deg,var(--mut) 50%,transparent 50%);background-position:calc(100% - 20px) 50%,calc(100% - 14px) 50%;background-size:6px 6px;background-repeat:no-repeat;padding-right:36px}
input[type=range]{-webkit-appearance:auto;appearance:auto;padding:0;border:0;background:transparent;height:36px;accent-color:var(--acc)}
button{font-family:inherit;cursor:pointer}
button:focus-visible,summary:focus-visible{outline:3px solid var(--acc);outline-offset:2px}
.pw{display:flex;gap:8px}
.pw input{flex:1;min-width:0}
.pw button{flex:none;width:76px;font-size:16px;font-weight:600;border:1px solid var(--line);border-radius:10px;background:transparent;color:var(--acc)}
.hint{color:var(--mut);font-size:15px;margin:8px 0 0}
.link{border:0;background:none;color:var(--acc);font-size:15px;font-weight:600;padding:8px 0}
.row{display:flex;align-items:center;gap:8px;padding:8px 0;border-bottom:1px solid var(--line)}
.row span{flex:1;min-width:0;overflow-wrap:anywhere}
.row button{flex:none;font-size:15px;font-weight:600;padding:8px 12px;border:1px solid var(--line);border-radius:10px;background:transparent;color:var(--bad)}
[hidden]{display:none!important}
.big{display:block;width:100%;font-size:18px;font-weight:600;padding:16px;border:0;border-radius:12px;background:var(--acc);color:#fff}
.btn2{display:block;width:100%;font-size:17px;font-weight:600;padding:14px;margin-top:8px;border:1px solid var(--line);border-radius:12px;background:transparent;color:var(--acc)}
button:disabled{opacity:.5}
.msg{margin:12px 0 0;font-weight:600}.msg:empty{display:none}
.ok{color:var(--ok)}.bad{color:var(--bad)}
summary{font-size:19px;font-weight:600;cursor:pointer}
#grid{display:grid;grid-template-columns:repeat(auto-fill,minmax(124px,1fr));gap:16px 8px;margin:16px 0 0}
.ph{text-align:center;min-width:0}
.ph .pic{display:block;width:112px;height:112px;margin:0 auto;padding:3px;border:3px solid transparent;border-radius:50%;background:none}
.ph.cur .pic{border-color:var(--acc)}
.ph img{display:block;width:100%;height:100%;border-radius:50%;background:var(--line)}
.ph .bar{display:flex;justify-content:center;gap:4px;margin-top:4px}
.ph .bar button{width:38px;height:38px;border:1px solid var(--line);border-radius:10px;background:transparent;color:var(--acc);padding:0;display:flex;align-items:center;justify-content:center}
.ph .bar .del{color:var(--bad)}
svg{display:block;fill:none;stroke:currentColor;stroke-width:2;stroke-linecap:round;stroke-linejoin:round}
#ed{position:fixed;inset:0;z-index:5;overflow:auto;background:var(--bg);padding:16px}
#ed>div{max-width:400px;margin:0 auto}
#view{display:block;width:100%;max-width:min(400px,56vh);aspect-ratio:1;margin:12px auto 4px;border-radius:14px;background:#000;touch-action:none;cursor:grab}
#view:active{cursor:grabbing}
.two{display:flex;gap:8px}.two button{flex:1}
</style></head><body><main>
<h1>Photo Display</h1>
<p class="sub" id="sub">Loading...</p>

<div class="card" id="phBox" hidden><h2>Photos</h2>
<p class="hint" id="room"></p>
<div id="grid"></div>
<input type="file" id="file" accept="image/*" multiple hidden>
<button type="button" class="big" id="add" style="margin-top:16px">Add photos</button>
<p class="msg" id="phMsg" role="status"></p>
<p class="hint" id="phHint">Tap a photo to show it on the display now. Use the arrows to change the order.</p>
</div>

<div class="card" id="optBox" hidden><h2>Slideshow</h2>
<label for="secs">Show each photo for</label>
<select id="secs"><option value="5">5 seconds</option><option value="10">10 seconds</option><option value="15">15 seconds</option><option value="30">30 seconds</option><option value="60">1 minute</option><option value="300">5 minutes</option><option value="900">15 minutes</option><option value="3600">1 hour</option><option value="21600">6 hours</option><option value="86400">1 day</option></select>
<label for="shuf">Order</label>
<select id="shuf"><option value="0">In the order above</option><option value="1">Shuffled</option></select>
<label for="br">Brightness: <span id="brVal">100%</span></label>
<input type="range" id="br" min="10" max="100" step="10" value="100">
<p class="hint">This screen's backlight is always on, so lower settings darken the picture instead.</p>
<p class="hint" id="optMsg" role="status">Changes are saved straight away.</p>
</div>

<details class="card" id="wifiBox"><summary id="wifiHead">Wi-Fi</summary>
<label for="net">Wi-Fi network</label>
<select id="net"></select>
<div id="otherBox" hidden>
<label for="other">Network name (exactly as it appears)</label>
<input id="other" autocapitalize="none" autocomplete="off" autocorrect="off" spellcheck="false" maxlength="32">
</div>
<p class="hint" id="netHint">Looking for networks...</p>
<button type="button" id="rescan" class="link" hidden>Search again</button>
<div id="savedBox" hidden>
<label>Saved networks</label>
<div id="saved"></div>
<p class="hint">The display remembers up to 5 networks and joins whichever one is in range when it starts. To add one for another place, choose "Other network" and type its name and password.</p>
</div>
<label for="psk">Wi-Fi password</label>
<div class="pw"><input id="psk" type="password" autocapitalize="none" autocomplete="off" autocorrect="off" spellcheck="false" maxlength="64"><button type="button" id="pskShow">Show</button></div>
<button id="save" type="button" class="big" style="margin-top:16px">Save and connect</button>
<p class="msg" id="msg" role="status"></p>
</details>

<details class="card" id="devBox" hidden><summary>Device</summary>
<label for="ar">Restart if Wi-Fi is lost for 20 minutes</label>
<select id="ar"><option value="0">Off</option><option value="1">On</option></select>
<p class="hint">The photos carry on without Wi-Fi either way. A restart usually gets this page back. It won't restart while a phone is connected to its setup hotspot.</p>
<p class="hint" id="arMsg" role="status"></p>
<label>Software</label>
<p class="hint" id="fwVer"></p>
<button type="button" id="fwBtn" class="btn2">Check for updates</button>
<p class="hint">If there's a newer version, it installs straight away and the display restarts. Your photos are kept. Don't unplug it while it installs.</p>
<p id="fwMsg" class="hint" role="status"></p>
</details>
</main>

<div id="ed" role="dialog" aria-modal="true" aria-labelledby="edHead" hidden><div>
<h2 id="edHead">Position the photo</h2>
<p class="hint" style="margin-top:0">Drag to move it, pinch or use the slider to zoom. The circle is what the display shows.</p>
<canvas id="view" tabindex="0" aria-label="Photo preview. Arrow keys move it, plus and minus zoom."></canvas>
<label for="zoom" style="margin-top:4px">Zoom</label>
<input type="range" id="zoom" min="0" max="1000" value="0">
<button type="button" class="big" id="edAdd" style="margin-top:12px">Add to the display</button>
<div class="two"><button type="button" class="btn2" id="edRot">Rotate</button><button type="button" class="btn2" id="edSkip">Cancel</button></div>
<button type="button" class="btn2" id="edAll" hidden></button>
<p class="msg" id="edMsg" role="status"></p>
</div></div>
<script>
var $=function(i){return document.getElementById(i)};
var info={ap:true,photos:[]},gotNets=false,OTHER="__other__",KEEP="__keep__";
function post(url,body){return fetch(url,{method:"POST",headers:{"Content-Type":"application/x-www-form-urlencoded"},body:body||""}).then(function(r){if(!r.ok)throw 0;return r;});}

// ---------- photos on the display ----------
var shown="",thumbs={},thumbQ=[],thumbBusy=false;
// One at a time: the display's web server is small
function nextThumb(){
  if(thumbBusy||!thumbQ.length)return;
  var t=thumbQ.shift();thumbBusy=true;
  fetch("/photo?id="+t.id).then(function(r){if(!r.ok)throw 0;return r.blob();}).then(function(b){
    thumbs[t.id]=URL.createObjectURL(b);
    Array.prototype.forEach.call(document.querySelectorAll('img[data-id="'+t.id+'"]'),function(i){i.src=thumbs[t.id];});
  }).catch(function(){if(t.n<3)thumbQ.push({id:t.id,n:t.n+1});}).then(function(){thumbBusy=false;setTimeout(nextThumb,thumbQ.length&&thumbQ[0].n?800:0);});
}
var ICON={l:"M15 5l-7 7 7 7",r:"M9 5l7 7-7 7",x:"M5 7h14M10 7V4h4v3M7 7l1 13h8l1-13"};
function iconBtn(k,label,fn,cls){
  var b=document.createElement("button");b.type="button";b.setAttribute("aria-label",label);b.title=label;if(cls)b.className=cls;
  b.innerHTML='<svg width="20" height="20" viewBox="0 0 24 24" aria-hidden="true"><path d="'+ICON[k]+'"/></svg>';b.onclick=fn;return b;
}
function move(i,d){
  var a=info.photos.slice(),j=i+d;if(j<0||j>=a.length)return;
  var t=a[i];a[i]=a[j];a[j]=t;info.photos=a;drawGrid();
  post("/photos","act=order&ids="+a.join(",")).catch(function(){say("Couldn't save the order - try again.",1);loadInfo();});
}
function say(t,bad){$("phMsg").className="msg "+(bad?"bad":"ok");$("phMsg").textContent=t;}
function drawGrid(){
  var p=info.photos,key=p.join(",")+"|"+info.cur;if(key===shown)return;shown=key;
  var g=$("grid");g.innerHTML="";
  p.forEach(function(id,i){
    var d=document.createElement("div");d.className="ph"+(id===info.cur?" cur":"");
    var b=document.createElement("button");b.type="button";b.className="pic";b.setAttribute("aria-label","Show photo "+(i+1)+" now");
    var m=document.createElement("img");m.alt="";m.setAttribute("data-id",id);
    if(thumbs[id])m.src=thumbs[id];else if(!thumbQ.some(function(q){return q.id===id;}))thumbQ.push({id:id,n:0});
    b.appendChild(m);
    b.onclick=function(){post("/photos","act=show&id="+id).then(function(){info.cur=id;drawGrid();}).catch(function(){say("Couldn't reach the display - try again.",1);});};
    var bar=document.createElement("div");bar.className="bar";
    var l=iconBtn("l","Move photo "+(i+1)+" earlier",function(){move(i,-1);}),r=iconBtn("r","Move photo "+(i+1)+" later",function(){move(i,1);});
    l.disabled=i===0;r.disabled=i===p.length-1;
    bar.appendChild(l);
    bar.appendChild(iconBtn("x","Remove photo "+(i+1),function(){
      if(!confirm("Remove this photo from the display?"))return;
      post("/photos","act=del&id="+id).then(function(){say("Removed.");return loadInfo();}).catch(function(){say("Couldn't remove it - try again.",1);});
    },"del"));
    bar.appendChild(r);d.appendChild(b);d.appendChild(bar);g.appendChild(d);
  });
  nextThumb();
  $("room").textContent=!info.max?"This display has no photo storage. Flash it once over USB.":p.length?p.length+" of "+info.max+" photos used":"No photos yet. There's room for "+info.max+".";
  $("add").disabled=!info.max||p.length>=info.max;
  $("add").textContent=info.max&&p.length>=info.max?"Full - remove a photo to add more":"Add photos";
  $("phHint").hidden=!p.length;
}

// ---------- choosing and positioning ----------
// img = the photo, shrunk to a sensible size; z = zoom (1 = just fills the square); x,y = the point of
// the photo at the middle of the view
var OUT=240,queue=[],total=0,done=0,added=0,cur=null,view=$("view"),ctx=view.getContext("2d");
$("add").onclick=function(){$("file").click();};
$("file").onchange=function(){
  var f=Array.prototype.slice.call(this.files);this.value="";if(!f.length)return;
  var room=info.max-info.photos.length;
  $("phMsg").textContent="";
  if(f.length>room){say("There's only room for "+room+" more, so the first "+room+" of "+f.length+" were taken.",1);f=f.slice(0,room);}
  queue=f;total=f.length;done=0;added=0;nextPhoto();
};
function loadFile(f){
  return new Promise(function(ok,no){
    var u=URL.createObjectURL(f),im=new Image();
    im.onload=function(){
      var w=im.naturalWidth,h=im.naturalHeight;
      if(!w||!h){URL.revokeObjectURL(u);no();return;}
      // Enough detail left for 5x zoom, without phones running out of memory
      var k=Math.min(1,1200/Math.min(w,h),4096/Math.max(w,h)),c=document.createElement("canvas");
      c.width=Math.max(1,Math.round(w*k));c.height=Math.max(1,Math.round(h*k));
      var x=c.getContext("2d");x.fillStyle="#000";x.fillRect(0,0,c.width,c.height);
      x.imageSmoothingQuality="high";x.drawImage(im,0,0,c.width,c.height);URL.revokeObjectURL(u);ok(c);
    };
    im.onerror=function(){URL.revokeObjectURL(u);no();};im.src=u;
  });
}
function nextPhoto(){
  cur=null;
  if(!queue.length){closeEd();return;}
  var f=queue.shift();done++;
  $("ed").hidden=false;document.body.style.overflow="hidden";
  $("edHead").textContent=total>1?"Photo "+done+" of "+total:"Position the photo";
  $("edSkip").textContent=total>1?"Skip":"Cancel";
  $("edAll").hidden=!queue.length;$("edAll").textContent="Add this and the other "+queue.length+", centred";
  busy(true);edSay("Opening...");
  loadFile(f).then(function(c){start(c);edSay("");busy(false);},function(){
    edSay("");busy(false);say("\""+f.name+"\" couldn't be opened as a picture.",1);nextPhoto();});
}
function closeEd(){
  $("ed").hidden=true;document.body.style.overflow="";cur=null;queue=[];
  if(added)say(added===1?"Added - it's on the display now.":added+" photos added.");
  loadInfo();
}
function edSay(t,bad){$("edMsg").className="msg"+(bad?" bad":"");$("edMsg").textContent=t;}
function busy(b){["edAdd","edRot","edSkip","edAll","zoom"].forEach(function(i){$(i).disabled=b;});}
function start(c){
  cur={img:c,z:1,x:c.width/2,y:c.height/2};
  // Zoomed right out, the whole photo fits inside the square
  cur.min=Math.min(c.width,c.height)/Math.max(c.width,c.height);cur.max=5;
  clamp();paint();
}
// Photo pixels across the square at the current zoom
function span(p){return Math.min(p.img.width,p.img.height)/p.z;}
function clamp(){
  var p=cur;p.z=Math.max(p.min,Math.min(p.max,p.z));var s=span(p);
  function ax(v,n){return s>=n?n/2:Math.max(s/2,Math.min(n-s/2,v));}
  p.x=ax(p.x,p.img.width);p.y=ax(p.y,p.img.height);
  $("zoom").value=Math.round(1000*Math.log(p.z/p.min)/Math.log(p.max/p.min));
}
// The square as it will be sent, n pixels across
function render(c,p,n){
  var s=span(p),x=c.getContext("2d"),k=n/s;c.width=n;c.height=n;x.fillStyle="#000";x.fillRect(0,0,n,n);
  x.imageSmoothingEnabled=true;x.imageSmoothingQuality="high";
  x.drawImage(p.img,n/2-p.x*k,n/2-p.y*k,p.img.width*k,p.img.height*k);
}
function paint(){
  if(!cur)return;
  var n=Math.round((view.clientWidth||320)*Math.min(2,window.devicePixelRatio||1));
  render(view,cur,n);
  ctx.fillStyle="rgba(0,0,0,.62)";ctx.beginPath();ctx.rect(0,0,n,n);ctx.moveTo(n,n/2);ctx.arc(n/2,n/2,n/2,0,2*Math.PI);ctx.fill("evenodd");
  ctx.strokeStyle="rgba(255,255,255,.85)";ctx.lineWidth=n/200;ctx.beginPath();ctx.arc(n/2,n/2,n/2-n/400,0,7);ctx.stroke();
}
function zoomAt(z,fx,fy){// fx,fy: point kept still, -0.5..0.5 from the middle
  var p=cur,a=span(p);p.z=Math.max(p.min,Math.min(p.max,z));var b=span(p);
  p.x+=fx*(a-b);p.y+=fy*(a-b);clamp();paint();
}
$("zoom").oninput=function(){if(cur)zoomAt(cur.min*Math.pow(cur.max/cur.min,this.value/1000),0,0);};
var pts={};
function rel(e){var r=view.getBoundingClientRect();return{x:(e.clientX-r.left)/r.width-.5,y:(e.clientY-r.top)/r.height-.5};}
view.onpointerdown=function(e){if(!cur)return;try{view.setPointerCapture(e.pointerId);}catch(x){}pts[e.pointerId]=rel(e);e.preventDefault();};
view.onpointermove=function(e){
  var o=pts[e.pointerId];if(!o||!cur||$("edAdd").disabled)return;
  var ids=Object.keys(pts),q=rel(e),s=span(cur);
  if(ids.length===1){cur.x-=(q.x-o.x)*s;cur.y-=(q.y-o.y)*s;clamp();paint();}
  else if(ids.length===2){
    var t=pts[ids[0]===String(e.pointerId)?ids[1]:ids[0]];
    var d0=Math.hypot(o.x-t.x,o.y-t.y),d1=Math.hypot(q.x-t.x,q.y-t.y);
    cur.x-=(q.x-o.x)/2*s;cur.y-=(q.y-o.y)/2*s;
    zoomAt(cur.z*(d0>.01?d1/d0:1),(q.x+t.x)/2,(q.y+t.y)/2);
  }
  pts[e.pointerId]=q;
};
view.onpointerup=view.onpointercancel=view.onlostpointercapture=function(e){delete pts[e.pointerId];};
view.addEventListener("wheel",function(e){if(!cur||$("edAdd").disabled)return;e.preventDefault();var q=rel(e);zoomAt(cur.z*Math.exp(-e.deltaY*.002),q.x,q.y);},{passive:false});
view.onkeydown=function(e){
  if(!cur||$("edAdd").disabled)return;var s=span(cur)*.03,k=e.key;
  if(k==="ArrowLeft")cur.x-=s;else if(k==="ArrowRight")cur.x+=s;else if(k==="ArrowUp")cur.y-=s;else if(k==="ArrowDown")cur.y+=s;
  else if(k==="+"||k==="=")cur.z*=1.08;else if(k==="-")cur.z/=1.08;else return;
  e.preventDefault();clamp();paint();
};
window.addEventListener("resize",paint);
$("edRot").onclick=function(){
  var a=cur.img,c=document.createElement("canvas"),x;c.width=a.height;c.height=a.width;x=c.getContext("2d");
  x.translate(c.width,0);x.rotate(Math.PI/2);x.drawImage(a,0,0);
  var nx=a.height-cur.y,ny=cur.x;cur.img=c;cur.x=nx;cur.y=ny;clamp();paint();
};
$("edSkip").onclick=function(){nextPhoto();};
// 240x240 JPEG. Shrunk in halves (sharper than one big step), quality lowered only if it won't fit
function encode(p){
  var s=span(p),n=OUT;while(n*2<=s&&n<1920)n*=2;
  var c=document.createElement("canvas");render(c,p,n);
  while(c.width>OUT){var d=document.createElement("canvas");d.width=d.height=c.width/2;var x=d.getContext("2d");x.imageSmoothingQuality="high";x.drawImage(c,0,0,d.width,d.height);c=d;}
  return new Promise(function(ok,no){
    (function go(q){c.toBlob(function(b){
      if(!b||b.type!=="image/jpeg"){no("This browser couldn't prepare the photo.");return;}
      if(b.size<=(info.maxb||32000))ok(b);else if(q>.25)go(q-.08);else no("That photo wouldn't shrink enough.");
    },"image/jpeg",q);})(.92);
  });
}
function send(p){
  return encode(p).then(function(b){
    return fetch("/photo",{method:"POST",headers:{"Content-Type":"image/jpeg"},body:b}).then(function(r){return r.json();},function(){throw "Couldn't reach the display - check you're on the same Wi-Fi and try again.";});
  }).then(function(j){
    if(!j.ok)throw j.error||"The display couldn't save it.";
    added++;info.photos=info.photos.concat([j.id]);
    return j.id;
  });
}
function fail(e){edSay(typeof e==="string"?e:"Something went wrong - try again.",1);busy(false);}
$("edAdd").onclick=function(){
  busy(true);edSay("Sending...");
  send(cur).then(function(id){post("/photos","act=show&id="+id).catch(function(){});edSay("");busy(false);nextPhoto();},fail);
};
$("edAll").onclick=function(){
  var bad=0;busy(true);
  function rest(){
    if(!queue.length){busy(false);edSay("");closeEd();if(bad)say(added+" added, "+bad+" couldn't be opened.",1);return;}
    done++;edSay("Sending "+done+" of "+total+"...");
    var f=queue.shift();
    return loadFile(f).then(function(c){
      cur=null;start(c);
      return send(cur).then(rest);
    },function(){bad++;return rest();});
  }
  edSay("Sending "+done+" of "+total+"...");
  // If one fails to send, the editor stays on it so it can be tried again
  send(cur).then(rest).catch(function(e){
    $("edHead").textContent="Photo "+done+" of "+total;$("edAll").hidden=!queue.length;$("edAll").textContent="Add this and the other "+queue.length+", centred";fail(e);});
};

// ---------- slideshow settings ----------
var optFilled=false;
function brLabel(){$("brVal").textContent=$("br").value+"%";}
function sendOpt(){
  $("optMsg").textContent="Saving...";
  post("/photos","act=opts&secs="+$("secs").value+"&shuf="+$("shuf").value+"&br="+$("br").value)
    .then(function(){$("optMsg").textContent="Saved.";}).catch(function(){$("optMsg").textContent="Couldn't save - try again.";});
}
$("secs").onchange=sendOpt;$("shuf").onchange=sendOpt;$("br").oninput=brLabel;$("br").onchange=sendOpt;

// ---------- device ----------
var arFilled=false,fwPoll=0;
$("ar").onchange=function(){
  $("arMsg").textContent="Saving...";
  post("/device","ar="+$("ar").value).then(function(){$("arMsg").textContent="Saved.";}).catch(function(){$("arMsg").textContent="Couldn't save - try again.";});
};
$("fwBtn").onclick=function(){
  $("fwBtn").disabled=true;$("fwMsg").textContent="Checking...";
  post("/fwcheck").then(function(){fwPoll=60;}).catch(function(){$("fwMsg").textContent="Couldn't start the check - try again.";$("fwBtn").disabled=false;});
};

// ---------- Wi-Fi ----------
$("pskShow").onclick=function(){var i=$("psk"),s=i.type==="password";i.type=s?"text":"password";this.textContent=s?"Hide":"Show";};
function showOther(){$("otherBox").hidden=$("net").value!==OTHER;}
$("net").onchange=showOther;
$("rescan").onclick=function(){loadNets(true);};
function fillNets(list){
  var sel=$("net"),prev=sel.value;sel.innerHTML="";
  if(!info.ap){sel.add(new Option("Keep current Wi-Fi"+(info.wifi?" ("+info.wifi+")":""),KEEP));}
  else{sel.add(new Option("Choose your network...",""));}
  list.forEach(function(n){sel.add(new Option(n.ssid+(n.lock?"":" (open)"),n.ssid));});
  sel.add(new Option("Other network (type the name)",OTHER));
  for(var k=0;k<sel.options.length;k++){if(sel.options[k].value===prev){sel.value=prev;break;}}
  showOther();
}
function showSaved(){
  var box=$("saved"),list=info.nets||[];$("savedBox").hidden=!list.length;
  box.innerHTML="";
  list.forEach(function(n){
    var row=document.createElement("div");row.className="row";
    var t=document.createElement("span");t.textContent=n+(n===info.wifi?"  (connected)":"");
    var b=document.createElement("button");b.type="button";b.textContent="Forget";
    b.onclick=function(){
      if(!confirm("Forget \""+n+"\"? The display won't join it after its next restart."))return;
      post("/forget","ssid="+encodeURIComponent(n)).then(function(){setTimeout(loadInfo,800);}).catch(function(){alert("Couldn't reach the display - try again.");});
    };
    row.appendChild(t);row.appendChild(b);box.appendChild(row);
  });
}
var scanTries=0;
function loadNets(fresh){
  // Setup hotspot: the captive portal's list. Home network: the display scans on request.
  var scan=!info.ap,url=scan?"/scan.json"+(fresh===true?"?fresh=1":""):"/config.json";
  if(scan){$("rescan").hidden=true;$("netHint").textContent="Searching for networks...";}
  return fetch(url,{cache:"no-store"}).then(function(r){if(!r.ok)throw 0;return r.json();}).then(function(j){
    var seen={},list=(j.aps||[]).filter(function(a){if(!a.ssid||seen[a.ssid])return false;seen[a.ssid]=1;return true;});
    list.sort(function(a,b){return b.rssi-a.rssi;});
    if(scan&&j.busy&&scanTries++<10){setTimeout(loadNets,2000);return;}
    scanTries=0;
    if(list.length){gotNets=true;fillNets(list);$("netHint").textContent="Not in the list? Choose \"Other network\" at the bottom.";}
    else if(scan){$("netHint").textContent="No networks found. Choose \"Other network\" to type one in.";}
    if(scan)$("rescan").hidden=false;
  }).catch(function(){
    if(!gotNets){fillNets([]);$("netHint").textContent=info.ap?"Couldn't list networks. Choose \"Other network\" and type the name.":"Only change this if the display is moving to a different Wi-Fi.";}
    if(scan)$("rescan").hidden=false;
  });
}
// On the home network the list is only fetched when the section is opened
$("wifiBox").addEventListener("toggle",function(){if($("wifiBox").open&&!info.ap&&!gotNets)loadNets();});
$("save").onclick=function(){
  var sel=$("net").value,ssid="",msg=$("msg");msg.className="msg bad";
  if(sel===OTHER)ssid=$("other").value.trim();else if(sel&&sel!==KEEP)ssid=sel;
  if(!ssid){msg.textContent=sel===OTHER?"Type the network's name first.":"Choose a Wi-Fi network first.";return;}
  $("save").disabled=true;
  post("/save","ssid="+encodeURIComponent(ssid)+"&psk="+encodeURIComponent($("psk").value)).then(function(){
    msg.className="msg ok";
    msg.textContent="Saved. The display restarts and joins \""+ssid+"\" (or another saved network in range)."+
      (info.ap?" Your phone will drop off the display's Wi-Fi - that's normal. Go back to your own Wi-Fi, then scan the code on the display to add photos.":"")+
      " If it shows \"Set up\" again after a couple of minutes, the Wi-Fi password was wrong - join its hotspot and try again.";
  }).catch(function(){msg.textContent="Couldn't save - check you're still on the display's Wi-Fi and try again.";})
  .then(function(){$("save").disabled=false;});
};

// ---------- status ----------
var first=true;
function loadInfo(){
  return fetch("/info.json",{cache:"no-store"}).then(function(r){return r.json();}).then(function(j){
    // Keep the photo list as it is while photos are being added
    if(!$("ed").hidden){j.photos=info.photos;}
    info=j;
    $("sub").textContent=j.ap?"Choose your home Wi-Fi, then press Save and connect. You add the photos after that.":"Choose the photos the display rotates through.";
    if(first){first=false;$("wifiBox").open=j.ap;$("wifiHead").textContent=j.ap?"Home Wi-Fi":"Wi-Fi";}
    $("phBox").hidden=$("optBox").hidden=$("devBox").hidden=j.ap;
    $("psk").placeholder=j.ap?"":"Only needed if adding a network";
    showSaved();
    if(!j.ap)drawGrid();
    // Filled in once, so a choice being made isn't overwritten by the refresh
    if(!optFilled){
      optFilled=true;var s=$("secs"),v=String(j.secs);
      if(!s.querySelector('option[value="'+v+'"]'))s.add(new Option(v+" seconds",v),0);
      s.value=v;$("shuf").value=String(j.shuf);$("br").value=String(j.br);brLabel();
    }
    if(!arFilled){arFilled=true;$("ar").value=j.ar?"1":"0";}
    $("fwVer").textContent="Version "+j.fwv;if(j.fwst)$("fwMsg").textContent=j.fwst;$("fwBtn").disabled=!!j.fwbusy;
  }).catch(function(){$("sub").textContent="Can't reach the display - are you still on its Wi-Fi?";});
}
loadInfo().then(function(){fillNets([]);if(info.ap)loadNets();});
// Only poll while the page is on screen
setInterval(function(){if(!document.hidden&&$("ed").hidden)loadInfo();},5000);
setInterval(function(){if(!document.hidden&&!gotNets&&info.ap)loadNets();},4000);
setInterval(function(){if(fwPoll>0&&!document.hidden){fwPoll--;loadInfo();}},1500);
</script>
</body></html>)HTML";

class SetupHandler : public AsyncWebHandler {
 public:
  bool canHandle(AsyncWebServerRequest *request) const override {
    char url_buf[AsyncWebServerRequest::URL_BUF_SIZE];
    esphome::StringRef url = request->url_to(url_buf);
    const auto method = request->method();
    if (url == "/save" || url == "/forget" || url == "/photos" || url == "/device" || url == "/fwcheck")
      return method == HTTP_POST;
    if (url == "/photo")
      return method == HTTP_POST || method == HTTP_GET;
    if (url == "/info.json" || url == "/scan.json")
      return method == HTTP_GET;
    // Firmware upload through the web page is always blocked (the hotspot is open);
    // updates come from the GitHub manifest or USB instead
    if (url == "/update")
      return true;
    // The captive portal's Wi-Fi scan list and save endpoint stay with it
    if (url == "/config.json" || url == "/wifisave")
      return false;
    if (method != HTTP_GET)
      return false;
    if (url == "/")
      return true;
    // While the setup hotspot is up, every other page (phone captive checks) gets this page
    return ap_active_();
  }

  // A photo arrives here in pieces and goes straight to flash
  void handleBody(AsyncWebServerRequest *request, uint8_t *data, size_t len, size_t index, size_t total) override {
    if (index == 0) {
      char url_buf[AsyncWebServerRequest::URL_BUF_SIZE];
      this->uploading_ = request->url_to(url_buf) == "/photo" && !ap_active_();
      if (this->uploading_)
        photos::upload_begin(total);
    }
    if (this->uploading_)
      photos::upload_data(data, len, index);
  }

  void handleRequest(AsyncWebServerRequest *request) override {
    char url_buf[AsyncWebServerRequest::URL_BUF_SIZE];
    esphome::StringRef url = request->url_to(url_buf);
    auto &s = shared();
    const bool uploaded = this->uploading_;
    this->uploading_ = false;

    if (url == "/update") {
      send_closed_(request, 403, "text/plain", "Firmware upload is disabled on this device");
      return;
    }
    if (url == "/save") {
      {
        std::lock_guard<std::mutex> guard(s.lock);
        s.ssid = request->arg("ssid");
        s.psk = request->arg("psk");
        s.pending = !s.ssid.empty();
      }
      send_closed_(request, 200, "application/json", "{\"ok\":true}");
      return;
    }
    if (url == "/forget") {
      {
        std::lock_guard<std::mutex> guard(s.lock);
        const std::string ssid = request->arg("ssid");
        if (!ssid.empty())
          s.forget.push_back(ssid);
      }
      send_closed_(request, 200, "application/json", "{\"ok\":true}");
      return;
    }
    // Everything about photos and the device is for the home network only: the setup hotspot is open
    if ((url == "/photo" || url == "/photos" || url == "/device" || url == "/fwcheck") && ap_active_()) {
      send_closed_(request, 403, "application/json", "{\"ok\":false,\"error\":\"Not available on the setup hotspot\"}");
      return;
    }
    if (url == "/photo" && request->method() == HTTP_POST) {
      uint32_t id = 0;
      const char *err = uploaded ? photos::upload_end(id) : "Nothing was sent";
      std::string out;
      if (err == nullptr) {
        out = "{\"ok\":true,\"id\":" + std::to_string(id) + "}";
      } else {
        out = "{\"ok\":false,\"error\":";
        json_str(out, err);
        out += "}";
      }
      send_closed_(request, 200, "application/json", out);
      return;
    }
    if (url == "/photo") {
      const int slot = photos::find_locked((uint32_t) strtoul(request->arg("id").c_str(), nullptr, 10));
      if (slot < 0) {
        send_closed_(request, 404, "text/plain", "No such photo");
        return;
      }
      // Sent straight from flash. Photos are only ever erased by this same task, so it can't change midway.
      auto *response = request->beginResponse(200, "image/jpeg", photos::jpeg((uint8_t) slot),
                                              photos::header((uint8_t) slot).len);
      response->addHeader("Cache-Control", "no-store");
      response->addHeader("Connection", "close");
      request->send(response);
      return;
    }
    if (url == "/photos") {
      const std::string act = request->arg("act");
      const uint32_t id = (uint32_t) strtoul(request->arg("id").c_str(), nullptr, 10);
      bool ok = true;
      if (act == "del") {
        ok = photos::remove(id);
      } else if (act == "show") {
        photos::show(id);
      } else if (act == "order") {
        photos::reorder(request->arg("ids"));
      } else if (act == "opts") {
        photos::set_options((uint32_t) strtoul(request->arg("secs").c_str(), nullptr, 10), request->arg("shuf") == "1",
                            atoi(request->arg("br").c_str()));
      } else {
        ok = false;
      }
      send_closed_(request, ok ? 200 : 404, "application/json", ok ? "{\"ok\":true}" : "{\"ok\":false}");
      return;
    }
    if (url == "/device" || url == "/fwcheck") {
      {
        std::lock_guard<std::mutex> guard(s.lock);
        if (url == "/device") {
          s.ar_value = request->arg("ar") == "1";
          s.ar_pending = true;
        } else if (!s.fw_busy) {
          s.fw_req = true;
          s.fw_busy = true;
          s.fw_status = "Checking...";
        }
      }
      send_closed_(request, 200, "application/json", "{\"ok\":true}");
      return;
    }
    if (url == "/scan.json") {
      std::string out = "{\"aps\":[";
      {
        std::lock_guard<std::mutex> guard(s.lock);
        // Results are reused for 20 s; "Search again" (fresh=1) always scans
        const bool stale = s.scan_done_ms == 0 || esphome::millis() - s.scan_done_ms > 20000 ||
                           request->hasArg("fresh");
        if (stale && !s.scan_busy) {
          s.scan_req = true;
          s.scan_busy = true;
        }
        for (size_t i = 0; i < s.scan_aps.size(); i++) {
          if (i)
            out += ',';
          out += "{\"ssid\":";
          json_str(out, s.scan_aps[i].ssid);
          out += ",\"rssi\":" + std::to_string(s.scan_aps[i].rssi);
          out += s.scan_aps[i].lock ? ",\"lock\":1}" : ",\"lock\":0}";
        }
        out += "],\"busy\":";
        out += s.scan_busy ? "true" : "false";
      }
      out += "}";
      send_closed_(request, 200, "application/json", out);
      return;
    }
    if (url == "/info.json") {
      const bool ap = ap_active_();
      std::string out = "{";
      {
        std::lock_guard<std::mutex> guard(s.lock);
        out += "\"ap\":";
        out += ap ? "true" : "false";
        out += ",\"wifi\":";
        json_str(out, s.wifi);
        out += ",\"fwv\":";
        json_str(out, s.fw_ver);
        out += ",\"fwst\":";
        json_str(out, s.fw_status);
        out += ",\"fwbusy\":";
        out += s.fw_busy ? "true" : "false";
        out += ",\"ar\":";
        out += s.auto_reboot ? "true" : "false";
        out += ",\"nets\":[";
        for (size_t i = 0; i < s.nets.size(); i++) {
          if (i)
            out += ',';
          json_str(out, s.nets[i]);
        }
        out += "],";
      }
      photos::json(out);
      out += "}";
      send_closed_(request, 200, "application/json", out);
      return;
    }
    auto *response = request->beginResponse(200, "text/html", reinterpret_cast<const uint8_t *>(SETUP_PAGE),
                                            sizeof(SETUP_PAGE) - 1);
    response->addHeader("Cache-Control", "no-store");
    response->addHeader("Connection", "close");
    request->send(response);
  }

 protected:
  bool uploading_{false};

  // Close the connection after every reply so an open page never holds sockets the
  // display needs for update checks
  static void send_closed_(AsyncWebServerRequest *request, int code, const char *type, const std::string &body) {
    auto *response = request->beginResponse(code, type, body);
    response->addHeader("Cache-Control", "no-store");
    response->addHeader("Connection", "close");
    request->send(response);
  }

  static bool ap_active_() {
    auto *w = esphome::wifi::global_wifi_component;
    return w != nullptr && w->is_ap_active() && !w->is_connected();
  }
};

// ---- Called from the YAML (main loop) ----

// Register before Wi-Fi starts so this handler is checked ahead of the captive portal's
inline void register_handler(const std::string &version) {
  {
    auto &s = shared();
    std::lock_guard<std::mutex> guard(s.lock);
    s.fw_ver = version;
  }
  esphome::web_server_base::global_web_server_base->add_handler_without_auth(new SetupHandler());
}

// Keep the web server running on the home network too (the captive portal stops its own use of it)
inline void start_lan_server() {
  static bool started = false;
  if (started)
    return;
  started = true;
  esphome::web_server_base::global_web_server_base->init();
}

// A Wi-Fi network was saved on the page
inline bool take_network(std::string &ssid, std::string &psk) {
  auto &s = shared();
  std::lock_guard<std::mutex> guard(s.lock);
  if (!s.pending)
    return false;
  ssid = std::move(s.ssid);
  psk = std::move(s.psk);
  s.ssid.clear();
  s.psk.clear();
  s.pending = false;
  return true;
}
// The restart option changed on the page, if it was
inline bool take_auto_reboot(bool &on) {
  auto &s = shared();
  std::lock_guard<std::mutex> guard(s.lock);
  if (!s.ar_pending)
    return false;
  on = s.ar_value;
  s.ar_pending = false;
  return true;
}
// "Check for updates" was pressed on the page
inline bool take_fw_check() {
  auto &s = shared();
  std::lock_guard<std::mutex> guard(s.lock);
  const bool r = s.fw_req;
  s.fw_req = false;
  return r;
}
// Current state, for the page
inline void publish(const std::string &wifi, bool auto_reboot, const std::string &fw_status, bool fw_busy) {
  auto &s = shared();
  std::lock_guard<std::mutex> guard(s.lock);
  s.wifi = wifi;
  if (!s.ar_pending)
    s.auto_reboot = auto_reboot;
  // A check just asked for keeps showing "Checking..." until the main loop has started it
  if (!s.fw_req) {
    s.fw_status = fw_status;
    s.fw_busy = fw_busy;
  }
}

// ---- Saved Wi-Fi networks (up to 5), like a phone ----
// ESPHome itself keeps only the last network entered. This list is stored in flash and
// handed to ESPHome before Wi-Fi starts; ESPHome then tries the network it last joined
// first (fast_connect) and falls back to the others, so the display joins whichever
// saved network is in range. Wiped by the BOOT-button factory reset like everything else.
static constexpr uint8_t MAX_NETS = 5;
struct SavedNet {
  char ssid[33];
  char psk[65];
} __attribute__((packed));
struct NetList {
  uint8_t count;
  SavedNet net[MAX_NETS];
} __attribute__((packed));

inline NetList &nets() {
  static NetList n{};
  return n;
}
inline esphome::ESPPreferenceObject &nets_pref() {
  static esphome::ESPPreferenceObject p =
      esphome::global_preferences->make_preference<NetList>(0x4C4E4554UL /* "LNET" */, true);
  return p;
}
inline void publish_networks_() {
  auto &s = shared();
  std::lock_guard<std::mutex> guard(s.lock);
  s.nets.clear();
  for (uint8_t i = 0; i < nets().count; i++)
    s.nets.emplace_back(nets().net[i].ssid);
}
inline void save_networks_() {
  nets_pref().save(&nets());
  esphome::global_preferences->sync();
  publish_networks_();
}

// Add a network, or update its password if it's already saved. New ones go at the end;
// when the list is full the oldest is dropped.
inline void remember_network(const std::string &ssid, const std::string &psk) {
  if (ssid.empty())
    return;
  auto &n = nets();
  for (uint8_t i = 0; i < n.count; i++) {
    if (ssid == n.net[i].ssid) {
      memset(n.net[i].psk, 0, sizeof(n.net[i].psk));
      strncpy(n.net[i].psk, psk.c_str(), sizeof(n.net[i].psk) - 1);
      save_networks_();
      ESP_LOGI("wifi_list", "Updated saved network '%s'", ssid.c_str());
      return;
    }
  }
  if (n.count == MAX_NETS) {
    ESP_LOGI("wifi_list", "List full, dropping oldest '%s'", n.net[0].ssid);
    memmove(&n.net[0], &n.net[1], sizeof(SavedNet) * (MAX_NETS - 1));
    n.count--;
  }
  SavedNet &e = n.net[n.count++];
  memset(&e, 0, sizeof(e));
  strncpy(e.ssid, ssid.c_str(), sizeof(e.ssid) - 1);
  strncpy(e.psk, psk.c_str(), sizeof(e.psk) - 1);
  save_networks_();
  ESP_LOGI("wifi_list", "Saved network '%s' (%u saved)", ssid.c_str(), n.count);
}

inline void forget_network(const std::string &ssid) {
  auto &n = nets();
  for (uint8_t i = 0; i < n.count; i++) {
    if (ssid == n.net[i].ssid) {
      memmove(&n.net[i], &n.net[i + 1], sizeof(SavedNet) * (n.count - i - 1));
      n.count--;
      memset(&n.net[n.count], 0, sizeof(SavedNet));
      save_networks_();
      ESP_LOGI("wifi_list", "Forgot network '%s' (%u saved)", ssid.c_str(), n.count);
      return;
    }
  }
}

// Main loop: act on "Forget" presses from the page
inline void handle_forget() {
  std::vector<std::string> todo;
  {
    auto &s = shared();
    std::lock_guard<std::mutex> guard(s.lock);
    todo.swap(s.forget);
  }
  for (const auto &f : todo)
    forget_network(f);
}

// Main loop: run a Wi-Fi scan when the page asks for one while on the home network.
// ESPHome collects the results when the scan finishes (set_keep_scan_results(true) in
// on_boot keeps every network, not just saved ones); they're read here a few seconds later.
inline void service_scan() {
  static bool running = false;
  static uint32_t started = 0;
  auto &s = shared();
  auto *w = esphome::wifi::global_wifi_component;
  if (running) {
    if (esphome::millis() - started < 6000)
      return;
    running = false;
    std::vector<Shared::ScanAp> aps;
    for (const auto &r : w->get_scan_result()) {
      if (r.get_ssid().empty())
        continue;
      aps.push_back({std::string(r.get_ssid().c_str(), r.get_ssid().size()), r.get_rssi(), r.get_with_auth()});
    }
    ESP_LOGD("wifi_list", "Scan for the page: %u networks", (unsigned) aps.size());
    std::lock_guard<std::mutex> guard(s.lock);
    s.scan_aps = std::move(aps);
    s.scan_busy = false;
    s.scan_done_ms = esphome::millis() | 1;
    return;
  }
  bool req;
  {
    std::lock_guard<std::mutex> guard(s.lock);
    req = s.scan_req;
    s.scan_req = false;
  }
  if (!req)
    return;
  bool ok = false;
  if (w->is_connected()) {
    wifi_scan_config_t cfg{};
    cfg.show_hidden = false;
    cfg.scan_type = WIFI_SCAN_TYPE_ACTIVE;
    cfg.scan_time.active.min = 100;
    cfg.scan_time.active.max = 300;
    const esp_err_t err = esp_wifi_scan_start(&cfg, false);
    ok = err == ESP_OK;
    if (!ok)
      ESP_LOGW("wifi_list", "Scan didn't start: %s", esp_err_to_name(err));
  }
  if (ok) {
    running = true;
    started = esphome::millis();
  } else {
    std::lock_guard<std::mutex> guard(s.lock);
    s.scan_busy = false;  // page shows what it has (or "Other network")
  }
}

// Call from on_boot BEFORE Wi-Fi starts (priority above 250). Loads the list and puts it in
// place of the five placeholder networks in the YAML (they're only there because ESPHome sizes
// its own list from them). With nothing saved, ESPHome's list is left empty and the setup
// hotspot starts straight away.
inline void load_networks_into_wifi() {
  auto &n = nets();
  NetList loaded{};
  if (nets_pref().load(&loaded) && loaded.count <= MAX_NETS)
    n = loaded;
  else
    n = NetList{};
  auto *w = esphome::wifi::global_wifi_component;
  w->clear_sta();
  for (uint8_t i = 0; i < n.count; i++) {
    esphome::wifi::WiFiAP ap{};
    ap.set_ssid(n.net[i].ssid);
    ap.set_password(n.net[i].psk);
    w->add_sta(ap);
    ESP_LOGI("wifi_list", "Saved network %u: '%s'", i + 1, n.net[i].ssid);
  }
  publish_networks_();
}

}  // namespace photo_setup

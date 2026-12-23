#pragma once
// Phone-friendly setup page for the LibreLinkUp display.
// Served in front of ESPHome's captive portal: it answers "/" (and every page while the
// setup hotspot is up, so phones open it automatically), while the captive portal still
// supplies the Wi-Fi scan list (/config.json). The YAML picks up saved values on the main loop.
// The "Bluetooth (Zukka)" reading source only appears on the page when the firmware calls
// set_bluetooth_supported(true), and the "Display" section (graph length, theme) only when
// it calls set_display_options(true) (round build), and the "Device" section (restart if
// Wi-Fi is lost, check for updates) only when it calls set_device_options(true, version)
// (round build), so builds without them are unchanged.
//
// ESP32-C3 round display's copy: the same as the other displays' file except for
//  - load_networks_into_wifi(), which needs the five placeholder networks in
//    glucose-round-c3.yaml. That way it builds on ESPHome 2026.11 and 2026.12.
//  - a fourth reading source, "Zukka + Nightscout" (auto).
//  - the wording about brightness (this display's backlight really dims).
// Don't swap it with the copy in another display's folder.

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>

#include <esp_random.h>
#include <esp_wifi.h>

#include "esphome/core/application.h"
#include "esphome/core/hal.h"
#include "esphome/core/log.h"
#include "esphome/core/preferences.h"
#include "esphome/core/string_ref.h"
#include "esphome/components/web_server_base/web_server_base.h"
#include "esphome/components/wifi/wifi_component.h"

namespace libre_setup {

// Values handed between the web server task and the main loop
struct Submitted {
  std::string ssid, psk, email, password;
  std::string source, ns_url, ns_token;  // source: "llu", "ns", "ble" or "auto"
};

struct Shared {
  std::mutex lock;
  bool pending = false;
  Submitted sub;
  // Snapshot for the page, refreshed by the main loop
  std::string email, wifi, status, source, ns_url;
  bool has_password = false;
  bool has_ns_token = false;
  bool ap = true;
  // Saved Wi-Fi networks (names only) for the page, and "Forget" requests from it
  bool multi = false;  // this firmware keeps a list of networks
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
  // Home Assistant (optional, Freenove build): this display's own API encryption key
  std::string ha_key, ha_host;
  // This firmware can take readings over Bluetooth from the Zukka app
  bool ble_ok = false;
  // Display section (round build): graph length in hours and light theme, current values
  // for the page, and a change from the page waiting for the main loop
  bool disp_ok = false;
  int graph_h = 6;
  bool light = false;
  int bright = 100;  // brightness %, 10-100
  bool disp_pending = false;
  int disp_graph_h = 6;
  bool disp_light = false;
  int disp_bright = 100;
  // Device section (round build): firmware version, last update-check result, and the
  // "restart if Wi-Fi is lost for 20 min" option; changes from the page wait for the main loop
  bool dev_ok = false;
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
<title>Glucose Display setup</title>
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
.pw{display:flex;gap:8px}
.pw input{flex:1;min-width:0}
.pw button{flex:none;width:76px;font-size:16px;font-weight:600;border:1px solid var(--line);border-radius:10px;background:transparent;color:var(--acc)}
.hint{color:var(--mut);font-size:15px;margin:8px 0 0}
.link{border:0;background:none;color:var(--acc);font-size:15px;font-weight:600;padding:8px 0}
.row{display:flex;align-items:center;gap:8px;padding:8px 0;border-bottom:1px solid var(--line)}
.row span{flex:1;min-width:0;overflow-wrap:anywhere}
.row button{flex:none;font-size:15px;font-weight:600;padding:8px 12px;border:1px solid var(--line);border-radius:10px;background:transparent;color:var(--bad)}
[hidden]{display:none!important}
#save{display:block;width:100%;font-size:18px;font-weight:600;padding:16px;border:0;border-radius:12px;background:var(--acc);color:#fff}
#save:disabled{opacity:.5}
#msg{margin:14px 0 0;font-weight:600}
.ok{color:var(--ok)}.bad{color:var(--bad)}
#status{font-weight:600;margin-top:6px}
summary{font-size:19px;font-weight:600;cursor:pointer}
details ol{padding-left:20px;margin:12px 0}details li{margin:0 0 8px}details ul{padding-left:18px;margin:6px 0}
.btn2{display:block;width:100%;font-size:17px;font-weight:600;padding:14px;margin-top:8px;border:1px solid var(--line);border-radius:12px;background:transparent;color:var(--acc)}
.btn2:disabled{opacity:.5}
input[type=range]{-webkit-appearance:auto;appearance:auto;padding:0;border:0;background:transparent;height:36px;accent-color:var(--acc)}
</style></head><body><main>
<h1>Glucose Display</h1>
<p class="sub">Fill in both sections, then press <b>Save and connect</b>.</p>

<div class="card"><h2>Status</h2><div id="status">Loading...</div></div>

<details class="card" id="help"><summary>How to set up</summary>
<p><b>First, you need a LibreLinkUp account that can see the readings.</b> Skip to step 4 if you already see them in the LibreLinkUp app.</p>
<ol>
<li><b>Send an invite</b> (on the phone of the person wearing the sensor): open the FreeStyle Libre app, go to <b>Connected Apps</b>, then next to <b>LibreLinkUp</b> tap <b>Manage</b> (or <b>Connect</b>) and <b>Add connection</b>. Enter the name and email address of whoever will look after this display. Using a different email from the Libre app login avoids mixing the two accounts up.</li>
<li><b>Create the LibreLinkUp account</b> (on that person's phone): open the invite email and install the free <b>LibreLinkUp</b> app from the App Store or Google Play. Tap <b>Get Started Now</b>, accept the terms, and create an account using the <b>same email</b> the invite went to. Then confirm the account from the email Abbott sends.</li>
<li><b>Accept the invite</b> in the LibreLinkUp app, and check the readings appear there. If they don't show in the app, the display won't get them either.</li>
<li><b>Home Wi-Fi:</b> below, pick your network and type its password. Use <b>Show</b> to check it.</li>
<li><b>Readings:</b> leave it on <b>LibreLinkUp</b> and enter the LibreLinkUp email and password from step 2. This is the LibreLinkUp login, not the FreeStyle Libre app login.</li>
<li>Press <b>Save and connect</b>. Your phone will drop off the display's Wi-Fi - that's normal. The reading appears on the display within a minute or two.</li>
</ol>
<p><b>If the display shows SETUP again</b> after a couple of minutes, the Wi-Fi password was wrong: join the display's Wi-Fi again and retry.</p>
<p><b>If it says "Can't sign in"</b>, the LibreLinkUp email or password is wrong. Check them by signing in to the LibreLinkUp app.</p>
<p><b>To start again</b> (new router, new password, different account): hold the display's <b>BOOT</b> button for 5 seconds. It wipes the settings and shows SETUP.</p>
<p class="hint">Nightscout users: choose Nightscout under Readings and enter your site address.</p>
<p class="hint" id="bleHelp" hidden>Zukka (iPhone) users: choose Bluetooth under Readings, then add the display in Zukka as an M5Stack.</p>
</details>

<div class="card"><h2>1. Home Wi-Fi</h2>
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
<div class="pw"><input id="psk" type="password" autocapitalize="none" autocomplete="off" autocorrect="off" spellcheck="false" maxlength="64"><button type="button" data-for="psk">Show</button></div>
</div>

<div class="card"><h2>2. Readings</h2>
<label for="src">Get readings from</label>
<select id="src"><option value="llu">LibreLinkUp (FreeStyle Libre)</option><option value="ns">Nightscout</option></select>
<div id="lluBox">
<label for="email">LibreLinkUp email</label>
<input id="email" type="email" autocapitalize="none" autocomplete="username" autocorrect="off" spellcheck="false" maxlength="100">
<label for="pw">LibreLinkUp password</label>
<div class="pw"><input id="pw" type="password" autocapitalize="none" autocomplete="current-password" autocorrect="off" spellcheck="false" maxlength="100"><button type="button" data-for="pw">Show</button></div>
<p class="hint">Use the LibreLinkUp account that the Libre user has shared their readings with (invite accepted in the LibreLinkUp app).</p>
</div>
<div id="nsBox" hidden>
<label for="nsurl">Nightscout address</label>
<input id="nsurl" type="url" inputmode="url" placeholder="https://yoursite.example.com" autocapitalize="none" autocomplete="off" autocorrect="off" spellcheck="false" maxlength="100">
<label for="nstok">Access token (only if your site needs one)</label>
<div class="pw"><input id="nstok" type="password" autocapitalize="none" autocomplete="off" autocorrect="off" spellcheck="false" maxlength="100"><button type="button" data-for="nstok">Show</button></div>
<p class="hint" id="nsHint">Readings are shown in mmol/L.</p>
</div>
<div id="autoBox" hidden>
<p class="hint"><b>Zukka over Bluetooth first, with Nightscout behind it.</b> Nightscout fills in any missing readings (after switching on, for example) and takes over whenever Bluetooth stops. The display goes back to Bluetooth by itself. It needs the Nightscout address above.</p>
</div>
<div id="bleBox" hidden>
<p class="hint">Readings come straight from the <b>Zukka</b> app on an iPhone over Bluetooth, so the phone needs to stay in the same room as the display. Wi-Fi above is still used for the clock, software updates and this page.</p>
<p class="hint"><b>After saving:</b> open Zukka with the display nearby, add a Bluetooth device and choose <b>M5Stack</b>. The display shows "Phone connected", then the next reading.</p>
<p class="hint" id="bleHist">Zukka sends only new readings, so the graph fills in as they arrive. Any LibreLinkUp or Nightscout details already saved are kept, so you can switch back later without typing them again.</p>
</div>
</div>

<button id="save" type="button">Save and connect</button>
<p id="msg"></p>

<div class="card" id="dispBox" hidden><h2>Display</h2>
<label for="gh">Graph length</label>
<select id="gh"><option value="3">3 hours</option><option value="6">6 hours</option><option value="12">12 hours</option><option value="24">24 hours</option></select>
<label for="theme">Theme</label>
<select id="theme"><option value="dark">Dark</option><option value="light">Light</option></select>
<label for="br">Brightness: <span id="brVal">100%</span></label>
<input type="range" id="br" min="10" max="100" step="10" value="100">
<p class="hint">Also on the display itself: swipe up to the Settings screen.</p>
<p class="hint" id="dispMsg">Changes show on the display straight away - no need to press Save.</p>
</div>

<details class="card" id="haBox" hidden><summary>Home Assistant (advanced)</summary>
<p class="hint">Optional. Lets Home Assistant on this network control the screen brightness (Full, Half, Night, Off). Nothing else is shared.</p>
<ol>
<li>In Home Assistant go to <b>Settings &rarr; Devices &amp; services</b>. The display should be listed under <b>Discovered</b> (ESPHome) - press <b>Add</b>.<br>
If it isn't listed: <b>Add integration &rarr; ESPHome</b> and enter <b id="haHost"></b> (or the display's IP address).</li>
<li>When asked for the <b>encryption key</b>, paste this display's key:
<div class="pw" style="margin-top:8px"><input id="haKey" readonly value="Loading..."><button type="button" id="haCopy">Copy</button></div></li>
<li>You'll get a <b>Screen brightness</b> control for the display.</li>
</ol>
<p class="hint">Each display has its own key. Holding the BOOT button for 5 seconds (full reset) makes a new key - add the display to Home Assistant again after that.</p>
</details>

<div class="card" id="devBox" hidden><h2>Device</h2>
<label for="ar">Restart if Wi-Fi is lost for 20 minutes</label>
<select id="ar"><option value="0">Off</option><option value="1">On</option></select>
<p class="hint">A restart usually gets the Wi-Fi back. While it's still missing, the display tries again every 20 minutes. It won't restart while a phone is connected to its setup hotspot.</p>
<p class="hint" id="arMsg"></p>
<label>Software</label>
<p class="hint" id="fwVer"></p>
<button type="button" id="fwBtn" class="btn2">Check for updates</button>
<p class="hint">If there's a newer version, it installs straight away and the display restarts. Don't unplug it while it installs.</p>
<p id="fwMsg" class="hint"></p>
</div>
</main>
<script>
var $=function(i){return document.getElementById(i)};
var info={ap:true},gotNets=false,filled=false,OTHER="__other__",KEEP="__keep__";
Array.prototype.forEach.call(document.querySelectorAll(".pw button"),function(b){
  b.onclick=function(){var i=$(b.getAttribute("data-for"));var show=i.type==="password";i.type=show?"text":"password";b.textContent=show?"Hide":"Show";};
});
function showOther(){$("otherBox").hidden=$("net").value!==OTHER;}
$("net").onchange=showOther;
$("rescan").onclick=function(){loadNets(true);};
// Home Assistant key: only fetched when the section is opened
$("haBox").addEventListener("toggle",function(){
  if(!$("haBox").open)return;
  fetch("/ha.json",{cache:"no-store"}).then(function(r){return r.json();}).then(function(j){
    $("haKey").value=j.key||"Not available";$("haHost").textContent=j.host||"";
  }).catch(function(){$("haKey").value="Couldn't load - try again";});
});
$("haCopy").onclick=function(){
  var k=$("haKey");k.select();k.setSelectionRange(0,99);
  var done=function(){$("haCopy").textContent="Copied";setTimeout(function(){$("haCopy").textContent="Copy";},2000);};
  if(navigator.clipboard&&window.isSecureContext){navigator.clipboard.writeText(k.value).then(done);}
  else{try{document.execCommand("copy");done();}catch(e){}}
};
function showSrc(){var v=$("src").value;$("nsBox").hidden=v!=="ns"&&v!=="auto";$("lluBox").hidden=v!=="llu";$("autoBox").hidden=v!=="auto";$("bleBox").hidden=v!=="ble"&&v!=="auto";$("bleHist").hidden=v!=="ble";}
$("src").onchange=showSrc;
// Display section (round displays): applied as soon as a choice changes
var dispFilled=false;
function sendDisp(){
  $("dispMsg").textContent="Saving...";
  fetch("/display",{method:"POST",headers:{"Content-Type":"application/x-www-form-urlencoded"},body:"gh="+$("gh").value+"&theme="+$("theme").value+"&br="+$("br").value})
    .then(function(r){if(!r.ok)throw 0;$("dispMsg").textContent="Saved - the display has changed.";})
    .catch(function(){$("dispMsg").textContent="Couldn't save - try again.";});
}
function brLabel(){$("brVal").textContent=$("br").value+"%";}
$("gh").onchange=sendDisp;$("theme").onchange=sendDisp;
// Slider: the label follows the finger, the display changes when it's let go
$("br").oninput=brLabel;$("br").onchange=sendDisp;
// Device section (round displays): restart option and update check
var arFilled=false,fwPoll=0;
$("ar").onchange=function(){
  $("arMsg").textContent="Saving...";
  fetch("/device",{method:"POST",headers:{"Content-Type":"application/x-www-form-urlencoded"},body:"ar="+$("ar").value})
    .then(function(r){if(!r.ok)throw 0;$("arMsg").textContent="Saved.";})
    .catch(function(){$("arMsg").textContent="Couldn't save - try again.";});
};
$("fwBtn").onclick=function(){
  $("fwBtn").disabled=true;$("fwMsg").textContent="Checking...";
  fetch("/fwcheck",{method:"POST"}).then(function(r){if(!r.ok)throw 0;fwPoll=60;})
    .catch(function(){$("fwMsg").textContent="Couldn't start the check - try again.";$("fwBtn").disabled=false;});
};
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
  var box=$("saved"),list=info.nets||[];$("savedBox").hidden=!info.multi||!list.length;
  box.innerHTML="";
  list.forEach(function(n){
    var row=document.createElement("div");row.className="row";
    var t=document.createElement("span");t.textContent=n+(n===info.wifi?"  (connected)":"");
    var b=document.createElement("button");b.type="button";b.textContent="Forget";
    b.onclick=function(){
      if(!confirm("Forget \""+n+"\"? The display won't join it after its next restart."))return;
      fetch("/forget",{method:"POST",headers:{"Content-Type":"application/x-www-form-urlencoded"},body:"ssid="+encodeURIComponent(n)})
        .then(function(){setTimeout(loadInfo,800);});
    };
    row.appendChild(t);row.appendChild(b);box.appendChild(row);
  });
}
var scanTries=0;
function loadNets(fresh){
  // Setup hotspot: the captive portal's list. Home network (this firmware): the display scans on request.
  var scan=!info.ap&&!!info.multi;
  var url=scan?"/scan.json"+(fresh?"?fresh=1":""):"/config.json";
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
  });
}
function loadInfo(){
  return fetch("/info.json",{cache:"no-store"}).then(function(r){return r.json();}).then(function(j){
    info=j;$("status").textContent=j.status;
    // Bluetooth (Zukka) only on firmware that supports it
    if(j.ble&&!$("src").querySelector("option[value=ble]")){$("src").add(new Option("Bluetooth from the Zukka app (iPhone)","ble"));$("src").add(new Option("Zukka + Nightscout (automatic)","auto"));$("bleHelp").hidden=false;}
    if(!filled){filled=true;if(j.email)$("email").value=j.email;if(j.nsurl)$("nsurl").value=j.nsurl;
      $("src").value=(j.src==="ns"||((j.src==="ble"||j.src==="auto")&&j.ble))?j.src:"llu";showSrc();}
    $("pw").placeholder=j.has_pw?"Saved - leave blank to keep":"";
    $("nstok").placeholder=j.has_nstok?"Saved - leave blank to keep":"";
    $("psk").placeholder=j.ap?"":"Only needed if adding a network";
    showSaved();
    $("haBox").hidden=!j.ha||j.ap;
    // Filled in once, so a choice being made isn't overwritten by the 5-second refresh
    if(j.disp&&!dispFilled){dispFilled=true;$("gh").value=String(j.gh||6);$("theme").value=j.light?"light":"dark";
      $("br").value=String(j.br||100);brLabel();}
    $("dispBox").hidden=!j.disp||j.ap;
    if(j.dev&&!arFilled){arFilled=true;$("ar").value=j.ar?"1":"0";}
    if(j.dev){$("fwVer").textContent="Version "+(j.fwv||"?");if(j.fwst)$("fwMsg").textContent=j.fwst;$("fwBtn").disabled=!!j.fwbusy;}
    $("devBox").hidden=!j.dev||j.ap;
  }).catch(function(){$("status").textContent="Can't reach the display - is your phone still on its Wi-Fi?";});
}
$("save").onclick=function(){
  var sel=$("net").value,ssid="";
  if(sel===OTHER)ssid=$("other").value.trim();else if(sel&&sel!==KEEP)ssid=sel;
  var src=$("src").value,email=$("email").value.trim(),pw=$("pw").value,msg=$("msg");msg.className="bad";
  var nsurl=$("nsurl").value.trim(),nstok=$("nstok").value.trim();
  if(info.ap&&!ssid){msg.textContent="Choose your Wi-Fi network first.";return;}
  if(src==="llu"){
    if(!email){msg.textContent="Enter the LibreLinkUp email.";return;}
    if(!pw&&!info.has_pw){msg.textContent="Enter the LibreLinkUp password.";return;}
  }else if(src==="ns"||src==="auto"){
    if(!nsurl){msg.textContent="Enter your Nightscout address.";return;}
    if(!/^https?:\/\//i.test(nsurl))nsurl="https://"+nsurl;
  }
  $("save").disabled=true;
  var body="ssid="+encodeURIComponent(ssid)+"&psk="+encodeURIComponent($("psk").value)+"&src="+src+
    (src==="llu"?"&email="+encodeURIComponent(email)+"&pw="+encodeURIComponent(pw)
    :(src==="ns"||src==="auto")?"&nsurl="+encodeURIComponent(nsurl)+"&nstok="+encodeURIComponent(nstok):"");
  fetch("/save",{method:"POST",headers:{"Content-Type":"application/x-www-form-urlencoded"},body:body}).then(function(r){
    if(!r.ok)throw 0;msg.className="ok";
    msg.textContent=ssid?(info.multi?"Saved. The display restarts and joins \""+ssid+"\" (or another saved network in range). ":"Saved. The display is now joining \""+ssid+"\". ")+"Your phone will drop off the display's Wi-Fi - that's normal. "+(src==="ble"||src==="auto"?"Once the display is back, open Zukka nearby and add it as an M5Stack.":"Watch the display: the reading should appear within a minute or two.")+" If it shows SETUP again after a couple of minutes, the Wi-Fi password was wrong - reconnect and try again."
      :(src==="ble"||src==="auto"?"Saved. Once the display shows Bluetooth, open Zukka near it and add it as an M5Stack (Bluetooth device).":"Saved. Signing in with the new details - watch the display.");
  }).catch(function(){msg.textContent="Couldn't save - check your phone is still on the display's Wi-Fi and try again.";})
  .then(function(){$("save").disabled=false;});
};
showSrc();
loadInfo().then(function(){fillNets([]);loadNets();});
// Only poll while the page is on screen
setInterval(function(){if(!document.hidden)loadInfo();},5000);
setInterval(function(){if(!document.hidden&&!gotNets&&info.ap)loadNets();},4000);
// Faster while an update check runs
setInterval(function(){if(fwPoll>0&&!document.hidden){fwPoll--;loadInfo();}},1500);
</script>
</body></html>)HTML";

class SetupHandler : public AsyncWebHandler {
 public:
  bool canHandle(AsyncWebServerRequest *request) const override {
    char url_buf[AsyncWebServerRequest::URL_BUF_SIZE];
    esphome::StringRef url = request->url_to(url_buf);
    const auto method = request->method();
    const bool ap = ap_active_();
    if (url == "/save")
      return method == HTTP_POST;
    if (url == "/info.json")
      return method == HTTP_GET;
    if (url == "/forget")
      return method == HTTP_POST;
    if (url == "/scan.json")
      return method == HTTP_GET;
    if (url == "/ha.json")
      return method == HTTP_GET;
    if (url == "/display")
      return method == HTTP_POST;
    if (url == "/device" || url == "/fwcheck")
      return method == HTTP_POST;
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
    return ap;
  }

  void handleRequest(AsyncWebServerRequest *request) override {
    char url_buf[AsyncWebServerRequest::URL_BUF_SIZE];
    esphome::StringRef url = request->url_to(url_buf);
    auto &s = shared();

    if (url == "/update") {
      send_closed_(request, 403, "text/plain", "Firmware upload is disabled on this device");
      return;
    }
    if (url == "/save") {
      {
        std::lock_guard<std::mutex> guard(s.lock);
        s.sub.ssid = request->arg("ssid");
        s.sub.psk = request->arg("psk");
        s.sub.email = request->arg("email");
        s.sub.password = request->arg("pw");
        s.sub.source = request->arg("src");
        s.sub.ns_url = request->arg("nsurl");
        s.sub.ns_token = request->arg("nstok");
        s.pending = true;
      }
      send_closed_(request, 200, "application/json", "{\"ok\":true}");
      return;
    }
    if (url == "/display") {
      {
        std::lock_guard<std::mutex> guard(s.lock);
        const int gh = atoi(request->arg("gh").c_str());
        s.disp_graph_h = (gh == 3 || gh == 6 || gh == 12 || gh == 24) ? gh : s.graph_h;
        s.disp_light = request->arg("theme") == "light";
        const int br = atoi(request->arg("br").c_str());
        s.disp_bright = (br >= 10 && br <= 100) ? br : s.bright;
        s.disp_pending = true;
      }
      send_closed_(request, 200, "application/json", "{\"ok\":true}");
      return;
    }
    if (url == "/device" || url == "/fwcheck") {
      // Home network only (the setup hotspot is open), and only on firmware with the section
      if (!s.dev_ok || ap_active_()) {
        send_closed_(request, 403, "text/plain", "Not available");
        return;
      }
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
    if (url == "/ha.json") {
      std::string out = "{\"key\":";
      {
        std::lock_guard<std::mutex> guard(s.lock);
        // Only on the home network, never over the open setup hotspot
        json_str(out, ap_active_() ? std::string() : s.ha_key);
        out += ",\"host\":";
        json_str(out, s.ha_host);
      }
      out += "}";
      send_closed_(request, 200, "application/json", out);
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
    if (url == "/info.json") {
      std::string out = "{";
      {
        std::lock_guard<std::mutex> guard(s.lock);
        out += "\"ap\":";
        out += s.ap ? "true" : "false";
        out += ",\"has_pw\":";
        out += s.has_password ? "true" : "false";
        out += ",\"wifi\":";
        json_str(out, s.wifi);
        out += ",\"email\":";
        json_str(out, s.email);
        out += ",\"status\":";
        json_str(out, s.status);
        out += ",\"src\":";
        json_str(out, s.source);
        out += ",\"nsurl\":";
        json_str(out, s.ns_url);
        out += ",\"has_nstok\":";
        out += s.has_ns_token ? "true" : "false";
        out += ",\"multi\":";
        out += s.multi ? "true" : "false";
        out += ",\"ha\":";
        out += s.ha_key.empty() ? "false" : "true";
        out += ",\"ble\":";
        out += s.ble_ok ? "true" : "false";
        out += ",\"disp\":";
        out += s.disp_ok ? "true" : "false";
        out += ",\"gh\":" + std::to_string(s.graph_h);
        out += ",\"light\":";
        out += s.light ? "true" : "false";
        out += ",\"br\":" + std::to_string(s.bright);
        out += ",\"dev\":";
        out += s.dev_ok ? "true" : "false";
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
        out += "]";
      }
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
  // Close the connection after every reply so an open settings page never holds
  // sockets the display needs for LibreLinkUp and update checks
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

// ---- LibreLinkUp timestamps ----
// FactoryTimestamp is UTC in US format, e.g. "12/17/2026 6:25:00 PM". Returns Unix time, or 0.
inline int64_t parse_llu_time(const char *ts) {
  int mo = 0, d = 0, y = 0, h = 0, mi = 0, s = 0;
  char ampm[3] = {0};
  int n = sscanf(ts, "%d/%d/%d %d:%d:%d %2s", &mo, &d, &y, &h, &mi, &s, ampm);
  if (n < 6 || mo < 1 || mo > 12)
    return 0;
  if (n == 7 && (ampm[0] == 'P' || ampm[0] == 'p') && h < 12)
    h += 12;
  if (n == 7 && (ampm[0] == 'A' || ampm[0] == 'a') && h == 12)
    h = 0;
  int yy = y - (mo <= 2 ? 1 : 0);
  int era = (yy >= 0 ? yy : yy - 399) / 400;
  int yoe = yy - era * 400;
  int doy = (153 * (mo > 2 ? mo - 3 : mo + 9) + 2) / 5 + d - 1;
  int doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
  int64_t days = (int64_t) era * 146097 + doe - 719468;
  return days * 86400 + h * 3600 + mi * 60 + s;
}

// ---- LibreLinkUp regional servers ("" = global server api.libreview.io) ----
inline std::string region_url(const std::string &region) {
  return region.empty() ? std::string("https://api.libreview.io") : "https://api-" + region + ".libreview.io";
}
inline std::string region_from_url(const std::string &url) {
  const std::string pre = "https://api-", post = ".libreview.io";
  if (url.compare(0, pre.size(), pre) != 0 || url.size() <= pre.size() + post.size())
    return "";
  return url.substr(pre.size(), url.size() - pre.size() - post.size());
}

// ---- Called from the YAML (main loop) ----

// Home Assistant: hand the page this display's API key (base64) and its .local name
inline std::string base64(const uint8_t *d, size_t n) {
  static const char *T = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  std::string o;
  for (size_t i = 0; i < n; i += 3) {
    uint32_t v = d[i] << 16 | (i + 1 < n ? d[i + 1] << 8 : 0) | (i + 2 < n ? d[i + 2] : 0);
    o += T[(v >> 18) & 63];
    o += T[(v >> 12) & 63];
    o += i + 1 < n ? T[(v >> 6) & 63] : '=';
    o += i + 2 < n ? T[v & 63] : '=';
  }
  return o;
}
inline void set_home_assistant(const std::string &key_b64, const std::string &host) {
  auto &s = shared();
  std::lock_guard<std::mutex> guard(s.lock);
  s.ha_key = key_b64;
  s.ha_host = host;
}

// Offer "Bluetooth from the Zukka app" as a reading source on the page (4" build)
inline void set_bluetooth_supported(bool on) {
  auto &s = shared();
  std::lock_guard<std::mutex> guard(s.lock);
  s.ble_ok = on;
}

// Show the "Display" section (graph length, theme) on the page (round build)
inline void set_display_options(bool on) {
  auto &s = shared();
  std::lock_guard<std::mutex> guard(s.lock);
  s.disp_ok = on;
}
// Current graph length, theme and brightness, for the page
inline void publish_display(int graph_h, bool light, int bright) {
  auto &s = shared();
  std::lock_guard<std::mutex> guard(s.lock);
  s.graph_h = graph_h;
  s.light = light;
  s.bright = bright;
}
// A change made on the page, if there is one
inline bool take_display(int &graph_h, bool &light, int &bright) {
  auto &s = shared();
  std::lock_guard<std::mutex> guard(s.lock);
  if (!s.disp_pending)
    return false;
  graph_h = s.disp_graph_h;
  light = s.disp_light;
  bright = s.disp_bright;
  s.disp_pending = false;
  return true;
}

// Show the "Device" section (restart if Wi-Fi is lost, check for updates) on the page (round build)
inline void set_device_options(bool on, const std::string &version) {
  auto &s = shared();
  std::lock_guard<std::mutex> guard(s.lock);
  s.dev_ok = on;
  s.fw_ver = version;
}
// Current restart option and update-check status, for the page
inline void publish_device(bool auto_reboot, const std::string &fw_status, bool fw_busy) {
  auto &s = shared();
  std::lock_guard<std::mutex> guard(s.lock);
  s.auto_reboot = auto_reboot;
  // A check just asked for keeps showing "Checking..." until the main loop has started it
  if (!s.fw_req) {
    s.fw_status = fw_status;
    s.fw_busy = fw_busy;
  }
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

// Register before Wi-Fi starts so this handler is checked ahead of the captive portal's
inline void register_handler() {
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

inline bool take(Submitted &out) {
  auto &s = shared();
  std::lock_guard<std::mutex> guard(s.lock);
  if (!s.pending)
    return false;
  out = std::move(s.sub);
  s.sub = Submitted{};
  s.pending = false;
  return true;
}

inline void publish(const std::string &email, bool has_password, const std::string &wifi, const std::string &status,
                    bool ap, const std::string &source, const std::string &ns_url, bool has_ns_token) {
  auto &s = shared();
  std::lock_guard<std::mutex> guard(s.lock);
  s.email = email;
  s.has_password = has_password;
  s.wifi = wifi;
  s.status = status;
  s.ap = ap;
  s.source = source;
  s.ns_url = ns_url;
  s.has_ns_token = has_ns_token;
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
  s.multi = true;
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
    ESP_LOGD("wifi_list", "Scan for settings page: %u networks", (unsigned) aps.size());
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

// Nightscout direction -> the display's trend arrow (1 down .. 3 flat .. 5 up, 0 none)
inline int ns_trend(const std::string &d) {
  if (d == "DoubleUp" || d == "SingleUp") return 5;
  if (d == "FortyFiveUp") return 4;
  if (d == "Flat") return 3;
  if (d == "FortyFiveDown") return 2;
  if (d == "SingleDown" || d == "DoubleDown") return 1;
  return 0;
}

}  // namespace libre_setup

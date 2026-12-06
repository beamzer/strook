#include "Settings.h"

// Served at /settings. Reads and writes /api/settings; the city search runs in the browser against Open-Meteo's
// geocoding service, so the device only ever stores the name and coordinates.
const char SETTINGS_PAGE[] PROGMEM = R"HTML(<!doctype html>
<html lang="en"><head><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1">
<title>Strook settings</title>
<style>
body{font:16px/1.5 -apple-system,system-ui,sans-serif;max-width:520px;margin:24px auto;padding:0 16px;color:#d8f3ee;background:#0b1214}
h1{font-size:20px;margin:0 0 12px}h2{font-size:16px;margin:0 0 8px}small,.hint{color:#7fa39d;font-size:14px}
section{border:1px solid #24403c;border-radius:10px;padding:14px;margin:16px 0}
label{display:block;margin:10px 0 4px}
input[type=text],input[type=password]{width:100%;box-sizing:border-box;font:inherit;padding:8px;border:1px solid #24403c;border-radius:6px;background:#111c1f;color:inherit}
input[type=range]{width:100%}
button{font:inherit;padding:8px 14px;border:0;border-radius:6px;background:#2ee6c8;color:#0b1214;margin-top:10px;cursor:pointer}
ul{padding-left:0;list-style:none;margin:6px 0}li{padding:6px 8px;border-radius:6px;cursor:pointer}li:hover{background:#17292c}
code{background:#111c1f;padding:1px 4px;border-radius:4px}
a{color:#2ee6c8}#msg{min-height:1.5em}
</style></head><body>
<h1>Strook settings</h1>

<section><h2>Weather and clock</h2>
<label for="q">City</label>
<input type="text" id="q" placeholder="Search a city"><ul id="hits"></ul>
<div class="hint" id="where"></div>
<label><input type="checkbox" id="h24"> 24-hour clock</label>
<label for="volume">Timer alarm volume: <span id="vol_v"></span></label>
<input type="range" id="volume" min="0" max="100" step="5">
</section>

<section><h2>Spotify</h2>
<div>Status: <b id="sp_status">?</b></div>
<label for="sp_client">Client ID</label>
<input type="text" id="sp_client" autocomplete="off" spellcheck="false">
<label for="sp_token">Refresh token</label>
<input type="password" id="sp_token" autocomplete="off" placeholder="paste to connect, leave empty to keep">
<p class="hint">One-time setup: create an app at <a href="https://developer.spotify.com/dashboard" target="_blank">developer.spotify.com/dashboard</a>
with redirect URI <code>http://127.0.0.1:8888/callback</code> and the Web API, copy its Client ID here, then run
<code>python3 tools/spotify_auth.py &lt;client id&gt;</code> on your computer and paste the token it prints.
The app owner needs Spotify Premium. The token lasts 6 months; after that, run the script again.</p>
</section>

<button onclick="save()">Save</button>
<div id="msg"></div>

<script>
const $=id=>document.getElementById(id);
let cur={};
function show(){
  $('where').textContent=cur.city?`${cur.city} (${cur.lat}, ${cur.lon})`:'';
  $('h24').checked=cur.h24==='1';
  $('volume').value=cur.volume;$('vol_v').textContent=cur.volume;
  $('sp_client').value=cur.spotify_client||'';
  $('sp_status').textContent=cur.spotify;
}
async function load(){
  const t=await (await fetch('/api/settings')).text();
  cur={};t.split('\n').forEach(l=>{const i=l.indexOf('=');if(i>0)cur[l.slice(0,i)]=l.slice(i+1)});
  show();
}
$('volume').oninput=()=>{$('vol_v').textContent=$('volume').value};
let timer;
$('q').oninput=()=>{clearTimeout(timer);timer=setTimeout(search,300)};
async function search(){
  const q=$('q').value.trim();$('hits').innerHTML='';
  if(q.length<2)return;
  const r=await (await fetch('https://geocoding-api.open-meteo.com/v1/search?count=6&name='+encodeURIComponent(q))).json();
  (r.results||[]).forEach(c=>{
    const li=document.createElement('li');
    li.textContent=[c.name,c.admin1,c.country].filter(Boolean).join(', ');
    li.onclick=()=>{cur.city=c.name;cur.lat=c.latitude.toFixed(4);cur.lon=c.longitude.toFixed(4);$('hits').innerHTML='';$('q').value='';show()};
    $('hits').appendChild(li);
  });
}
async function save(){
  let body=`city=${cur.city}\nlat=${cur.lat}\nlon=${cur.lon}\nh24=${$('h24').checked?1:0}\nvolume=${$('volume').value}\nspotify_client=${$('sp_client').value.trim()}\n`;
  const tok=$('sp_token').value.trim();
  if(tok)body+=`spotify_token=${tok}\n`;
  const r=await fetch('/api/settings',{method:'POST',headers:{'X-Strook':'1'},body});
  $('msg').textContent=r.ok?'Saved':'Error: '+await r.text();
  $('sp_token').value='';
  load();
}
load();
</script></body></html>)HTML";

// Pagina web embebida (HTML + CSS + JS). Sin librerias ni recursos externos.
const char PAGINA[] = R"rawliteral(<!doctype html>
<html lang="es"><head><meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>ESP32 - Monitor Wi-Fi</title>
<style>
:root{--bg:#f4f6f8;--card:#fff;--tx:#1d2733;--sub:#667788;--ok:#2e7d32;--bad:#c62828;--line:#dde3e9;--acc:#1565c0}
@media(prefers-color-scheme:dark){:root{--bg:#12171c;--card:#1c242c;--tx:#e8edf2;--sub:#93a1b0;--ok:#66bb6a;--bad:#ef5350;--line:#2c3742;--acc:#64b5f6}}
*{box-sizing:border-box}
body{margin:0;background:var(--bg);color:var(--tx);font:15px/1.4 system-ui,sans-serif}
main{max-width:720px;margin:0 auto;padding:16px}
h1{font-size:18px;margin:4px 0 14px}
.card{background:var(--card);border:1px solid var(--line);border-radius:12px;padding:14px;margin-bottom:12px}
.estado{text-align:center;padding:20px 14px}
.estado b{display:block;font-size:26px;letter-spacing:.5px}
.estado span{color:var(--sub)}
.up b{color:var(--ok)}.down b{color:var(--bad)}
.grid{display:grid;grid-template-columns:repeat(2,1fr);gap:10px}
.m small{display:block;color:var(--sub);font-size:12px}
.m strong{font-size:19px;word-break:break-all}
table{width:100%;border-collapse:collapse;font-size:13px}
th,td{text-align:left;padding:5px 4px;border-bottom:1px solid var(--line)}
th{color:var(--sub);font-weight:600}
h2{font-size:14px;margin:0 0 10px;color:var(--sub);text-transform:uppercase;letter-spacing:.6px}
button{font:inherit;padding:9px 12px;border-radius:8px;border:1px solid var(--line);background:var(--card);color:var(--tx);cursor:pointer}
button.p{background:var(--acc);color:#fff;border-color:var(--acc)}
.fila{display:flex;flex-wrap:wrap;gap:8px;align-items:center;margin-top:8px}
input[type=number]{width:80px;font:inherit;padding:7px;border-radius:8px;border:1px solid var(--line);background:var(--card);color:var(--tx)}
.nota{color:var(--sub);font-size:12px;margin-top:8px}
#aviso{display:none;background:var(--bad);color:#fff;text-align:center;padding:8px;border-radius:8px;margin-bottom:12px}
</style></head><body><main>
<h1>ESP32 &middot; Reconexi&oacute;n Wi-Fi</h1>
<div id="aviso"></div>
<div id="est" class="card estado down"><b id="txt">Conectando...</b><span id="sub">&nbsp;</span></div>

<div class="card"><h2>Conexi&oacute;n</h2><div class="grid">
<div class="m"><small>Modo</small><strong id="modo">-</strong></div>
<div class="m"><small>Red</small><strong id="ssid">-</strong></div>
<div class="m"><small>IP</small><strong id="ip">-</strong></div>
<div class="m solosta"><small>Se&ntilde;al</small><strong id="rssi">-</strong></div>
<div class="m soloap"><small>Clientes conectados</small><strong id="cli">-</strong></div>
<div class="m"><small>Motor</small><strong id="motor">-</strong></div>
</div></div>

<div class="card"><h2>M&eacute;tricas</h2><div class="grid">
<div class="m"><small>Reconexiones</small><strong id="rec">-</strong></div>
<div class="m"><small>Disponibilidad</small><strong id="disp">-</strong></div>
<div class="m"><small>&Uacute;ltimo tiempo sin conexi&oacute;n</small><strong id="perd">-</strong></div>
<div class="m"><small>&Uacute;ltimo tiempo de reconexi&oacute;n</small><strong id="reco">-</strong></div>
<div class="m"><small>Promedio sin conexi&oacute;n</small><strong id="prom">-</strong></div>
<div class="m"><small>Total sin conexi&oacute;n</small><strong id="tot">-</strong></div>
<div class="m soloap"><small>Reinicios preventivos</small><strong id="prev">-</strong></div>
</div></div>

<div class="card soloap"><h2>Clientes del AP</h2>
<table><thead><tr><th>MAC</th><th>Se&ntilde;al</th></tr></thead>
<tbody id="lc"><tr><td colspan="2">Sin clientes</td></tr></tbody></table></div>

<div class="card"><h2>Historial de ca&iacute;das</h2>
<table><thead><tr><th>Hace</th><th>Sin conexi&oacute;n</th><th>Motivo</th><th>Tipo</th></tr></thead>
<tbody id="ev"><tr><td colspan="4">Sin eventos</td></tr></tbody></table></div>

<div class="card"><h2>Modo de operaci&oacute;n</h2>
<div class="fila"><button id="bSTA" onclick="modo(0)">Station (STA)</button>
<button id="bAP" onclick="modo(1)">Access Point (AP)</button></div>
<div class="nota">Al cambiar de modo el ESP32 se reinicia y hay que volver a conectarse:
en STA a la red del router (IP por monitor serie); en AP a la red del ESP32 (IP 192.168.4.1).</div></div>

<div class="card"><h2>Ca&iacute;das</h2>
<div class="fila"><button class="p" onclick="post('/falla')" id="bFalla">Provocar ca&iacute;da ahora</button>
<button class="soloap" onclick="post('/clientes')">Desconectar a todos los clientes</button></div>
<div class="fila"><label><input type="checkbox" id="iact" onchange="aplicar()"> Inyector autom&aacute;tico</label>
cada <input type="number" id="iint" min="10" max="3600" value="60"> s
<button onclick="aplicar()">Aplicar</button></div>
<div class="nota">El inyector solo corta el servicio; la recuperaci&oacute;n la hace la l&oacute;gica de reconexi&oacute;n del ESP32.</div></div>

<div class="card"><h2>Reconexi&oacute;n</h2>
<div class="fila"><label><input type="checkbox" id="aut" onchange="post('/auto?activo='+(this.checked?1:0))"> Reconexi&oacute;n autom&aacute;tica</label>
<button onclick="post('/reconectar')">Reconectar ahora</button></div>
<div class="fila soloap"><label><input type="checkbox" id="pre" onchange="post('/preventivo?activo='+(this.checked?1:0))"> Reinicio preventivo del AP sin clientes</label></div>
<div class="fila"><button onclick="post('/reset')">Reiniciar m&eacute;tricas</button></div>
<div class="nota">Con la reconexi&oacute;n autom&aacute;tica desactivada, el servicio queda ca&iacute;do hasta pulsar &quot;Reconectar ahora&quot;
(en modo AP, tambi&eacute;n hay que reconectar el celular).</div></div>
</main>
<script>
const $=id=>document.getElementById(id);
let d=null,tOk=Date.now(),sinResp=false;
const s=ms=>(ms/1000).toFixed(2)+' s';
function vis(cls,on){document.querySelectorAll('.'+cls).forEach(e=>{e.style.display=on?'':'none';});}
function pintar(){
  const ap=d.modo==='AP';
  $('aviso').style.display='none';
  vis('soloap',ap);vis('solosta',!ap);
  const e=$('est');e.className='card estado '+(d.conectado?'up':'down');
  if(ap){$('txt').textContent=d.conectado?'AP ACTIVO':'AP CAÍDO';}
  else{$('txt').textContent=d.conectado?'CONECTADO':'SIN CONEXIÓN';}
  $('sub').textContent=(ap&&d.conectado?d.clientes+' cliente(s) · ':'')+'Tiempo encendido: '+Math.round(d.uptime/1000)+' s';
  $('modo').textContent=ap?'Access Point':'Station';
  $('ssid').textContent=d.ssid;$('ip').textContent=d.ip;
  $('rssi').textContent=d.conectado?d.rssi+' dBm':'-';
  $('cli').textContent=d.clientes;
  $('motor').textContent=d.motor?'Girando':'Detenido';
  $('rec').textContent=d.reconexiones;
  $('disp').textContent=d.disponibilidad.toFixed(2)+' %';
  $('perd').textContent=d.reconexiones?s(d.ultimaPerdida):'-';
  $('reco').textContent=d.reconexiones?s(d.ultimaReconexion):'-';
  $('prom').textContent=d.reconexiones?s(d.promedio):'-';
  $('tot').textContent=s(d.perdidaTotal);
  $('prev').textContent=d.reinicios;
  $('bSTA').className=ap?'':'p';$('bAP').className=ap?'p':'';
  $('bFalla').textContent=ap?'Apagar el AP ahora':'Desconectar del router ahora';
  $('iact').checked=d.inyector;
  $('aut').checked=d.auto;$('pre').checked=d.preventivo;
  if(document.activeElement!==$('iint'))$('iint').value=d.intervalo;
  const lc=$('lc');lc.innerHTML='';
  if(!d.lista.length){lc.innerHTML='<tr><td colspan="2">Sin clientes</td></tr>';}
  d.lista.forEach(x=>{const r=lc.insertRow();r.insertCell().textContent=x.mac;r.insertCell().textContent=x.rssi+' dBm';});
  const b=$('ev');b.innerHTML='';
  if(!d.eventos.length){b.innerHTML='<tr><td colspan="4">Sin eventos</td></tr>';return;}
  d.eventos.forEach(x=>{
    const r=b.insertRow();
    r.insertCell().textContent=Math.round((d.uptime-x.t)/1000)+' s';
    r.insertCell().textContent=s(x.d);
    r.insertCell().textContent=x.m;
    r.insertCell().textContent=x.p?'Provocada':'Externa';
  });
}
function pintarSinResp(){
  const seg=Math.round((Date.now()-tOk)/1000);
  const a=$('aviso');a.style.display='block';
  a.textContent='Sin respuesta del ESP32 hace '+seg+' s (posible caída del Wi-Fi). Reintentando...';
  $('est').className='card estado down';
  $('txt').textContent='SIN RESPUESTA';
}
async function pedir(){
  const c=new AbortController(),t=setTimeout(()=>c.abort(),2000);
  try{
    const r=await fetch('/estado',{signal:c.signal,cache:'no-store'});
    d=await r.json();tOk=Date.now();sinResp=false;pintar();
  }catch(x){sinResp=true;pintarSinResp();}
  finally{clearTimeout(t);}
}
async function post(u){try{await fetch(u,{method:'POST'});}catch(x){}setTimeout(pedir,600);}
function aplicar(){post('/inyector?activo='+($('iact').checked?1:0)+'&intervalo='+$('iint').value);}
function modo(m){
  if(confirm('El ESP32 se reiniciará en modo '+(m?'Access Point':'Station')+'. ¿Continuar?'))post('/modo?ap='+m);
}
setInterval(pedir,1500);
setInterval(()=>{if(sinResp)pintarSinResp();},500);
pedir();
</script></body></html>)rawliteral";

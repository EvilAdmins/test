#pragma once
// =====================================================================
// Веб-интерфейс автоматики «тест» — одна страница, инлайн CSS/JS.
// Отдаётся по корню "/". Данные — GET /api/status, команды — POST /api/cmd.
// =====================================================================

static const char WEB_PAGE[] PROGMEM = R"HTML(<!DOCTYPE html>
<html lang="ru"><head><meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>Автоматика — контроль</title>
<style>
:root{--bg:#11161d;--card:#1b222c;--fg:#e8edf4;--acc:#4fc3f7;--ok:#66bb6a;--warn:#ef5350}
*{box-sizing:border-box;margin:0;padding:0;font-family:system-ui,sans-serif}
body{background:var(--bg);color:var(--fg);padding:12px;max-width:960px;margin:0 auto}
h1{font-size:1.2rem;margin-bottom:10px;display:flex;justify-content:space-between;align-items:center}
.grid{display:grid;grid-template-columns:repeat(auto-fit,minmax(140px,1fr));gap:10px;margin-bottom:14px}
.card{background:var(--card);border-radius:10px;padding:10px 12px}
.card .v{font-size:1.5rem;font-weight:700;color:var(--acc)}
.card .l{font-size:.75rem;opacity:.7}
.card.warn .v{color:var(--warn)}
.panel{background:var(--card);border-radius:10px;padding:12px;margin-bottom:14px}
.panel h2{font-size:.95rem;margin-bottom:8px}
.row{display:flex;flex-wrap:wrap;gap:8px}
button{background:#263041;color:var(--fg);border:1px solid #3a4a61;border-radius:8px;
padding:10px 16px;font-size:.9rem;cursor:pointer}
button.on{background:var(--ok);color:#06220a;border-color:var(--ok)}
button.stop{background:var(--warn);color:#fff;border-color:var(--warn)}
button:hover{filter:brightness(1.15)}
#status{font-size:.85rem;opacity:.8;min-height:1.2em}
#alarm{color:var(--warn);font-weight:700}
table{width:100%;border-collapse:collapse;font-size:.85rem}
td{padding:3px 6px;border-bottom:1px solid #2a3442}
td:last-child{text-align:right}
.log{font-size:.75rem;opacity:.75;white-space:pre-wrap;max-height:120px;overflow-y:auto}
@media(max-width:480px){.card .v{font-size:1.2rem}}
</style></head><body>
<h1>Автоматика <span id="mode">—</span></h1>
<div class="grid">
 <div class="card"><div class="v" id="tCube">—</div><div class="l">Куб, °C</div></div>
 <div class="card"><div class="v" id="tTsarga">—</div><div class="l">Царга, °C</div></div>
 <div class="card"><div class="v" id="tTca">—</div><div class="l">ТСА, °C</div></div>
 <div class="card"><div class="v" id="tSteam">—</div><div class="l">Пар/резерв, °C</div></div>
 <div class="card" id="w1c"><div class="v" id="tW1">—</div><div class="l">Вода вых.1, °C</div></div>
 <div class="card" id="w2c"><div class="v" id="tW2">—</div><div class="l">Вода вых.2, °C</div></div>
 <div class="card"><div class="v" id="flow">—</div><div class="l">Вода, л/мин</div></div>
 <div class="card"><div class="v" id="press">—</div><div class="l">Куб, кПа</div></div>
 <div class="card"><div class="v" id="power">—</div><div class="l">Мощность, Вт</div></div>
 <div class="card"><div class="v" id="energy">—</div><div class="l">Электр., кВт·ч</div></div>
 <div class="card"><div class="v" id="sel">—</div><div class="l">Отбор, мл/ч</div></div>
</div>
<div class="panel"><h2>Управление</h2>
 <div class="row">
  <button id="bRect">Ректификация</button>
  <button id="bNbk">НБК</button>
  <button id="bRazgon">Разгон</button>
  <button id="bPause">Пауза отбора</button>
  <button id="bStart">Старт</button>
  <button class="stop" id="bStop">Аварийный стоп</button>
 </div>
 <p id="status"></p><p id="alarm"></p>
</div>
<div class="panel"><h2>Отбор</h2>
 <div class="row" style="margin-bottom:8px">
  <button id="bHeads">Головы — узел №1</button>
  <button id="bBody">Тело — узел №2</button>
  <button id="bSelStop">Стоп отбора</button>
  <button id="bVolReset">Сброс объёмов</button>
 </div>
 <table><tr><td>Клапан узла №1 (ц. пастеризации)</td><td id="sVH">—</td></tr>
 <tr><td>Клапан узла №2 (над основной царгой)</td><td id="sVB">—</td></tr>
 <tr><td>Отобрано голов, мл</td><td id="sVolH">—</td></tr>
 <tr><td>Отобрано тела, мл</td><td id="sVolB">—</td></tr></table>
 <div class="row" style="margin-top:8px">
  <label>Головы, мл/ч <input id="iHeads" type="number" min="0" max="6000" style="width:90px"></label>
  <label>Тело, мл/ч <input id="iBody" type="number" min="0" max="6000" style="width:90px"></label>
  <button id="bRates">Сохранить скорости</button>
 </div>
</div>
<div class="panel"><h2>Уставки РМ2м / режимов</h2>
 <table><tr><td>Разгон (GPIO1)</td><td id="sRaz">—</td></tr>
 <tr><td>Пауза (GPIO2)</td><td id="sPau">—</td></tr>
 <tr><td>Стабилизация, с (уставка)</td><td id="sStab">—</td></tr>
 <tr><td>Дрейф Т царги, °C (допуск)</td><td id="sBand">—</td></tr></table>
</div>
<div class="panel"><h2>Журнал</h2><div class="log" id="log"></div></div>
<script>
let poll=null;
async function st(){try{
 const r=await fetch('/api/status');const d=await r.json();
 for(const [id,k] of [['tCube','cube'],['tTsarga','tsarga'],['tTca','tca'],['tSteam','spare'],
  ['tW1','water1'],['tW2','water2'],['flow','flow'],['press','press'],
  ['power','power'],['energy','energy'],['sel','sel']])
  document.getElementById(id).textContent=(d[k]==null||isNaN(d[k]))?'—':d[k];
 document.getElementById('w1c').className=d.water1>55?'card warn':'card';
 document.getElementById('w2c').className=d.water2>55?'card warn':'card';
 document.getElementById('mode').textContent=d.mode=='RECT'?'Ректификация':'НБК';
 document.getElementById('sRaz').textContent=d.razgon?'ВКЛ':'ВЫКЛ';
 document.getElementById('sPau').textContent=d.pause?'ВКЛ':'ВЫКЛ';
 document.getElementById('bRazgon').className=d.razgon?'on':'';
 document.getElementById('bPause').className=d.pause?'on':'';
 document.getElementById('bRect').className=d.mode=='RECT'?'on':'';
 document.getElementById('bNbk').className=d.mode=='NBK'?'on':'';
 document.getElementById('alarm').textContent=d.alarm?('ТРЕВОГА: '+d.alarmMsg):'';
 document.getElementById('sVH').textContent=d.vHeads?'ОТКРЫТ':'закрыт';
 document.getElementById('sVB').textContent=d.vBody?'ОТКРЫТ':'закрыт';
 document.getElementById('sVolH').textContent=d.volHead;
 document.getElementById('sVolB').textContent=d.volBody;
 document.getElementById('bHeads').className=d.selPhase=='HEADS'?'on':'';
 document.getElementById('bBody').className=d.selPhase=='BODY'?'on':'';
 if(!document.getElementById('iHeads').matches(':focus'))
   document.getElementById('iHeads').value=d.headsRate;
 if(!document.getElementById('iBody').matches(':focus'))
   document.getElementById('iBody').value=d.bodyRate;
 if(d.log){const el=document.getElementById('log');el.textContent=d.log.join('\n');el.scrollTop=el.scrollHeight;}
}catch(e){document.getElementById('status').textContent='Нет связи...'}}
async function cmd(c){await fetch('/api/cmd?c='+c,{method:'POST'});
 document.getElementById('status').textContent='Команда: '+c;st();}
bRect.onclick=()=>cmd('mode_rect'); bNbk.onclick=()=>cmd('mode_nbk');
bRazgon.onclick=()=>cmd('razgon'); bPause.onclick=()=>cmd('pause');
bStart.onclick=()=>cmd('start'); bStop.onclick=()=>cmd('stop');
bHeads.onclick=()=>cmd('sel_heads'); bBody.onclick=()=>cmd('sel_body');
bSelStop.onclick=()=>cmd('sel_stop'); bVolReset.onclick=()=>cmd('sel_reset');
bRates.onclick=()=>{fetch('/api/set?heads='+iHeads.value+'&body='+iBody.value,{method:'POST'})
 .then(()=>{document.getElementById('status').textContent='Скорости сохранены';st();});};
st(); poll=setInterval(st,2000);
</script></body></html>)HTML";

#pragma once
// =====================================================================
// Веб-интерфейс автоматики «тест» — одна страница, инлайн CSS/JS.
// Дизайн и структура повторяют веб-морду avtomatika-ui:
// вкладки «Процесс» / «Отбор и клапаны» / «Калибровка» / «Журнал».
// Данные: GET /api/status (JSON). Команды: POST /api/cmd?c=<cmd>.
// Настройки: POST /api/set?..., POST /api/set_ds?o0=..&o3=.. и POST /api/set_rtd?o0=..&o1=..
// Сеть: вкладка «Сеть» — точка доступа + домашний Wi-Fi (POST /api/wifi).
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
nav{display:flex;gap:6px;margin-bottom:12px;flex-wrap:wrap}
nav button{background:var(--card);color:var(--fg);border:0;border-radius:8px;padding:8px 14px;cursor:pointer;font-size:.95rem}
nav button.act{background:var(--acc);color:#111;font-weight:600}
.grid{display:grid;grid-template-columns:repeat(auto-fit,minmax(130px,1fr));gap:10px;margin-bottom:14px}
.card{background:var(--card);border-radius:10px;padding:10px 12px}
.card .v{font-size:1.4rem;font-weight:700;color:var(--acc)}
.card .l{font-size:.72rem;opacity:.7}
.card.warn .v{color:var(--warn)}
.panel{background:var(--card);border-radius:10px;padding:12px;margin-bottom:12px}
.panel h2{font-size:1rem;margin-bottom:8px;color:var(--acc)}
.row{display:flex;flex-wrap:wrap;gap:10px;align-items:center}
label{font-size:.9rem;display:inline-flex;gap:6px;align-items:center}
input[type=number]{width:80px;background:#0f141b;color:var(--fg);border:1px solid #2a3340;border-radius:6px;padding:5px 6px}
button.cmd{background:#2a3543;color:var(--fg);border:0;border-radius:8px;padding:8px 14px;cursor:pointer;font-size:.9rem}
button.cmd.go{background:var(--ok);color:#111}
button.cmd.stop{background:var(--warn);color:#111}
.seg{display:inline-flex;border:1px solid #2a3340;border-radius:8px;overflow:hidden}
.seg button{background:transparent;color:var(--fg);border:0;padding:7px 14px;cursor:pointer;font-size:.85rem}
.seg button[aria-checked=true]{font-weight:700}
/* единый образец подсветки всех seg-переключателей (T-017 визуал), как в облачной морде:
   АВТО — синий, ВКЛ — зелёный, ВЫКЛ — красный (для НО-клапанов положение = питание) */
.seg button[data-w=auto][aria-checked=true],.seg button[data-m=auto][aria-checked=true]{background:var(--acc);color:#04202e}
.seg button[data-w=on][aria-checked=true],.seg button[data-m=on][aria-checked=true]{background:var(--ok);color:#06220a}
.seg button[data-w=off][aria-checked=true],.seg button[data-m=off][aria-checked=true]{background:var(--warn);color:#fff}
.seg button[data-p="1"][aria-checked=true]{background:var(--ok);color:#06220a}
table{width:100%;border-collapse:collapse;font-size:.9rem}
th,td{text-align:left;padding:4px 6px;border-bottom:1px solid #2a3340}
.badge{padding:3px 10px;border-radius:12px;font-size:.8rem;font-weight:700;background:var(--warn);color:#111}
#logBox{font-family:monospace;font-size:.78rem;white-space:pre-wrap;max-height:280px;overflow-y:auto;background:#0f141b;border-radius:8px;padding:8px}
.note{font-size:.75rem;opacity:.7;margin-top:6px}
/* Режим «Облако»: на страницах (кроме «Сеть») активны только аварийный стоп и вода */
body[data-src="cloud"] section:not(#t-net) button:not(.cloud-allow){opacity:.3;pointer-events:none}
body[data-src="cloud"] section:not(#t-net) input:not(.cloud-allow){opacity:.4;pointer-events:none}

/* Облако: на вкладке «Сеть» доступен только модуль «Источник управления» */
body[data-src="cloud"] #t-net .panel:not(:first-of-type) button,
body[data-src="cloud"] #t-net .panel:not(:first-of-type) input,
body[data-src="cloud"] #t-net .panel:not(:first-of-type) select{opacity:.4;pointer-events:none}
@media(max-width:640px){.grid{grid-template-columns:repeat(auto-fit,minmax(110px,1fr))}.card .v{font-size:1.15rem}}
</style></head><body>
<div id="connWarn" hidden style="position:fixed;top:0;left:0;right:0;z-index:999;background:#b3261e;color:#fff;padding:10px 14px;font-weight:600;text-align:center">⚠️ ОБРЫВ СВЯЗИ С АВТОМАТИКОЙ — данные не обновляются более 30 секунд</div>
<h1>Автоматика — контроль <span id="wifiInd" style="font-size:.8rem;font-weight:400;opacity:.8"></span> <span id="clk" style="font-size:.85rem;font-weight:400;opacity:.7"></span> <span id="sdInd" style="font-size:.75rem;font-weight:400;opacity:.7"></span> <span id="alarmBadge" class="badge" style="display:none">АВАРИЯ</span></h1>
<nav id="tabs">
 <button data-t="ov" class="act">Процесс</button>
 <button data-t="valves">Отбор и клапаны</button>
 <button data-t="cal">Калибровка</button>
 <button data-t="net">Сеть</button>
 <button data-t="log">Журнал</button>
</nav>

<!-- ===== ПРОЦЕСС ===== -->
<section id="t-ov">
 <div class="grid">
  <div class="card"><div class="v" id="vCube">—</div><div class="l">Куб, °C</div></div>
  <div class="card"><div class="v" id="vTs1">—</div><div class="l">Царга 1 (верх), °C</div></div>
  <div class="card"><div class="v" id="vTs2">—</div><div class="l">Царга 2 (низ), °C</div></div>
  <div class="card"><div class="v" id="vTca">—</div><div class="l">ТСА, °C</div></div>
  <div class="card"><div class="v" id="vW1">—</div><div class="l">Вода вых.1, °C</div></div>
  <div class="card"><div class="v" id="vW2">—</div><div class="l">Вода вых.2, °C</div></div>
  <div class="card"><div class="v" id="vP">—</div><div class="l">Куб, кПа</div></div>
  <div class="card"><div class="v" id="vPow">—</div><div class="l">Электр., Вт</div></div>
  <div class="card"><div class="v" id="vEn">—</div><div class="l">Электр., кВт·ч</div></div>
  <div class="card"><div class="v" id="vWL">—</div><div class="l">Расход воды, л</div></div>
  <div class="card" id="cLeak"><div class="v" id="vLeak">—</div><div class="l">Протечка (периметр)</div></div>
  <div class="card"><div class="v" id="vFlow">—</div><div class="l">Вода, л/мин</div></div>
 </div>
 <div class="panel"><h2>Этапы</h2>
  <div class="row">
   <button class="cmd" id="qRaz">Разгон</button>
   <button class="cmd" id="qPause">Пауза отбора</button>
   <button class="cmd go" id="qStart">Старт</button>
   <button class="cmd stop cloud-allow" id="qStop" title="Аварийный стоп — доступен и из облака">Стоп</button>
   <button class="cmd go" id="qClear" title="Снимает все ограничения, наложенные аварией (открывает клапан воды №2, снимает РМ-2м с паузы), и запускает процесс заново: разгон → стабилизация → возврат в фазу, которая была до аварии (головы/тело). Итог продолжает считаться.">Снять аварию</button>
  </div>
  <div class="row" style="margin-top:8px"><span>Режим отбора: <b id="selPh">—</b></span>
   <span>Разгон: <b id="stRaz">—</b></span><span>Пауза: <b id="stPau">—</b></span></div>
 </div>
 <div class="panel"><h2>Отбор (мл/ч)</h2>
  <table>
   <tr><th>Узел</th><th>Скорость</th><th>Клапан</th><th>Отобрано</th></tr>
   <tr><td>№1 головы основные</td><td id="rhRate">—</td><td id="rhValve">—</td><td id="rhVol">—</td></tr>
   <tr><td>№1 головы (ц. пастеризации)</td><td id="rpRate">—</td><td id="rpValve">—</td><td id="rpVol">—</td></tr>
   <tr><td>№2 тело</td><td id="rbRate">—</td><td id="rbValve">—</td><td id="rbVol">—</td></tr>
  </table>
 </div>
</section>

<!-- ===== ОТБОР И КЛАПАНЫ ===== -->
<section id="t-valves" hidden>
 <div class="panel"><h2>Клапаны отбора</h2>
  <table>
   <tr><th>Клапан</th><th>Пин</th><th>Состояние</th><th>Доза</th><th>Ручной режим</th></tr>
   <tr><td>Узел №1 — головы</td><td>GPIO10</td><td id="cl1">—</td><td id="cd1">—</td>
    <td><span class="seg" id="sel1Seg" role="radiogroup" aria-label="Узел №1: АВТО / ВЫКЛ / ВКЛ"><button data-m="auto" aria-checked="true">АВТО</button><button data-m="off" aria-checked="false">ВЫКЛ</button><button data-m="on" aria-checked="false">ВКЛ</button></span></td></tr>
   <tr><td>Узел №2 — тело</td><td>GPIO11</td><td id="cl2">—</td><td id="cd2">—</td>
    <td><span class="seg" id="sel2Seg" role="radiogroup" aria-label="Узел №2: АВТО / ВЫКЛ / ВКЛ"><button data-m="auto" aria-checked="true">АВТО</button><button data-m="off" aria-checked="false">ВЫКЛ</button><button data-m="on" aria-checked="false">ВКЛ</button></span></td></tr>
   <tr><td>Вода охлаждения (НО)</td><td>GPIO16</td><td id="clW">—</td><td>—</td>
    <td><span class="seg" id="w1Seg" role="radiogroup" aria-label="Вода охлаждения: АВТО / ВЫКЛ / ВКЛ"><button data-w="auto" aria-checked="true">АВТО</button><button data-w="off" aria-checked="false">ВЫКЛ</button><button data-w="on" aria-checked="false">ВКЛ</button></span></td></tr>
   <tr><td>Вода №2 (перекрытие при проливе, НО)</td><td>GPIO47</td><td id="clW2">—</td><td>—</td>
    <td><span class="seg" id="w2Seg" role="radiogroup" aria-label="Вода №2: АВТО / ВЫКЛ / ВКЛ"><button data-m="auto" aria-checked="true">АВТО</button><button data-m="off" aria-checked="false">ВЫКЛ</button><button data-m="on" aria-checked="false">ВКЛ</button></span></td></tr>
  </table>
  <p class="note" style="margin-top:6px">Ручной режим: АВТО — управляет автоматика; ВКЛ/ВЫКЛ — принудительно, до смены режима (после перезагрузки куба — АВТО). Вода — НО: ВКЛ = питание → ЗАКРЫТ, ВЫКЛ = без питания → ОТКРЫТ. Пролив и «Аварийный стоп» перекрывают Воду №2 при любом ручном режиме.</p>
 </div>
 <div class="panel"><h2>Настройки дозирования</h2>
  <div class="row">
   <label>Период, с <input id="dPer" type="number" min="2" max="60" style="width:60px"></label>
   <label>Скорость голов, мл/ч <input id="dH" type="number" style="width:80px"></label>
   <label>Объём голов, мл <input id="dVH" type="number" min="0" style="width:75px"></label>
   <label>Скорость голов в пастеризации, мл/ч <input id="dHP" type="number" min="0" style="width:70px"></label>
   <label>Отбор голов в пастеризации
    <span class="seg" id="pasSeg" role="radiogroup">
     <button data-p="1">ВКЛ</button><button data-p="0">ВЫКЛ</button></span></label>
   <label>Скорость тела, мл/ч <input id="dB" type="number" style="width:80px"></label>
   <label>Объём тела, мл <input id="dVB" type="number" min="0" style="width:80px"></label>
   <button class="cmd" id="dSave">Сохранить</button>
  </div>
  <div id="dWarn" style="display:none;margin-top:6px;font-size:.85rem;color:var(--warn)"></div>
  <p class="note">Доля открытия = скорость ÷ поток при 100% («Счетчик расхода воды» и «Счетчик отбора» на вкладке «Калибровка»). При достижении целевого объёма голов — автопереход к телу; тела — завершение процесса с итогом в журнале.</p>
 </div>
 <div class="panel"><h2>Старт-стоп (отбор тела)</h2>
  <div class="note">Старт-стоп тела выполняется автоматикой Ректификации: контроль дрейфа Т царги (band 0.3 °C ставит паузу отбора). Параметры задаются в config.h.</div>
 </div>
 <div class="panel"><h2>Калькулятор отбора</h2>
  <div class="row">
   <label>Объём сырца, л <input id="cRaw" type="number" min="0.01" step="0.1" style="width:75px" placeholder="напр. 12.5"></label>
   <label>Крепость сырца, % <input id="cAbv" type="number" min="1" max="100" step="0.1" style="width:60px" placeholder="напр. 35"></label>
   <label>Головы, % от АС <input id="cPH" type="number" min="0" max="40" value="10" style="width:55px"></label>
   <label>Хвосты, % от АС <input id="cPT" type="number" min="0" max="40" value="15" style="width:55px"></label>
   <label>Выход, % <input id="cOut" type="number" min="50" max="100" step="0.1" value="96.6" style="width:75px"></label>
   <button class="cmd" id="cCalc">Рассчитать</button>
   <button class="cmd" id="cApply">Утвердить настройки</button>
  </div>
  <div id="cRes" style="display:none;margin-top:6px;font-size:.9rem"></div>
 </div>
 <div class="panel"><h2>Вода</h2>
  <div class="row">
   <span>Клапан воды (НО):</span>
   <span class="seg" id="waterSeg" role="radiogroup">
    <button class="cloud-allow" data-w="auto">АВТО</button><button class="cloud-allow" data-w="off">ВЫКЛ</button><button class="cloud-allow" data-w="on">ВКЛ</button></span>
   <span id="waterHint" style="font-size:.8rem;opacity:.7"></span>
  </div>
  <div class="row" style="margin-top:8px">
   <span>Клапан воды №2 (пролив, НО) — GPIO47:</span>
   <b id="w2State">—</b>
   <button class="cmd go" id="qClear2" title="Снимает все ограничения, наложенные аварией (открывает клапан воды №2, снимает РМ-2м с паузы), и запускает процесс заново: разгон → стабилизация → возврат в фазу, которая была до аварии (головы/тело)">Снять аварию</button>
  </div>
  <div class="row" style="margin-top:8px">
   <label>Макс, °C <input id="wTMax" type="number" step="0.1" style="width:70px"></label>
   <label>Мин, °C <input id="wTMin" type="number" step="0.1" style="width:70px"></label>
   <button class="cmd" id="wTCtlSave">Сохранить</button>
   <span style="font-size:.85rem;opacity:.7">Текущая: <b id="wCtlT">—</b> °C (макс. из вых.1 и вых.2), клапан: <b id="wCtlState">—</b></span>
  </div>
  <p class="note">НО-клапаны: питание ВКЛ = закрыт, ВЫКЛ = открыт. Клапан №1, режим АВТО: при T ≥ Макс питание выключается — клапан открывается (вода охлаждает); при T ≤ Мин — включается, закрывается. Между порогами — гистерезис. При аварии (кроме пролива) питание снимается — клапан открыт. Клапан №2 перекрывает подачу воды при срабатывании датчика пролива (GPIO14) и по «Аварийному стопу»; перекрытие держится до «Снять аварию» (процесс перезапускается: разгон → стабилизация → возврат в доаварийную фазу отбора).</p>
 </div>
</section>

<!-- ===== КАЛИБРОВКА ===== -->
<section id="t-cal" hidden>
 <div class="panel"><h2>Привязка датчиков</h2>
  <div id="dsBindTbl"></div>
 </div>
 <div class="panel"><h2>Смещения DS18B20, °C</h2>
  <div class="row" id="calDs"></div>
  <button class="cmd" id="calDsSave" style="margin-top:8px">Сохранить</button>
  <p class="note">Датчики DS18B20 привязаны по серийным номерам.</p>
 </div>
 <div class="panel"><h2>Смещения PT1000 (MAX31865), °C</h2>
  <div class="row" id="calRtd"></div>
  <button class="cmd" id="calRtdSave" style="margin-top:8px">Сохранить</button>
  <p class="note">«Царга 1 (верх)» и «Царга 2 (низ)» — PT1000 в гильзе из нерж. стали через MAX31865 (4-wire, опорный резистор 4300 Ом).</p>
 </div>
 <div class="panel"><h2>Счетчик расхода воды</h2>
  <div class="row"><label>Импульсов на литр (YF-S201) <input id="calFlow" type="number" style="width:80px"></label>
  <span style="font-size:.85rem;opacity:.7">Текущий расчётный расход: <b id="calFlowV">—</b> л/мин</span></div>
  <div class="row" style="margin-top:8px">
   <label>Поток клапана 100%, мл/ч <input id="dMax" type="number" style="width:80px"></label>
   <button class="cmd" id="dMaxSave">Сохранить</button>
   <span style="font-size:.85rem;opacity:.7">Пропускная способность клапана подачи воды при 100% открытия.</span>
  </div>
  <p class="note">Калибровка по датчику: при полностью открытом клапане воды возьми показание «расход» (л/мин), умножь на 60 000 и введи в поле выше (2.5 л/мин → 150000 мл/ч).</p>
 </div>
 <div class="panel"><h2>Счетчик отбора</h2>
  <div class="row">
   <label>Поток клапана голов, мл/ч <input id="dHMax" type="number" style="width:80px"></label>
   <label>Поток клапана тела, мл/ч <input id="dBMax" type="number" style="width:80px"></label>
   <button class="cmd" id="dTOSave">Сохранить</button>
  </div>
  <p class="note">Пропускная способность клапанов отбора (узлы №1 и №2) при 100% открытия; используется для расчёта доли открытия в дозировании.</p>
 </div>
 <div class="panel"><h2>Давление в кубе</h2>
  <div class="row"><span style="font-size:.85rem;opacity:.7">Сейчас: <b id="calPv">—</b> кПа</span></div>
  <p class="note">Калибровка давления задаётся в config.h (PRESSURE_ZERO_V, PRESSURE_KPA_PER_V).</p>
 </div>
 <div class="panel"><h2>PZEM-004T (электричество)</h2>
  <div class="row"><span style="font-size:.85rem;opacity:.7">Сейчас: <b id="calPwV">—</b> Вт / <b id="calEnV">—</b> кВт·ч</span></div>
 </div>
</section>

<!-- ===== СЕТЬ ===== -->
<section id="t-net" hidden>
 <div class="panel"><h2>Источник управления</h2>
  <div class="row">
   <label><input type="radio" name="src" value="local"> Локально (IP куба)</label>
   <label><input type="radio" name="src" value="cloud"> Облако (MQTT, из интернета)</label>
  </div>
  <p class="note">«Локально» — полное управление: морда общается с кубом напрямую.
  «Облако» — команды идут через MQTT-брокер, из интернета активны только
  <b>аварийный стоп</b> и <b>клапан воды</b>; процесс идёт по настройкам, заданным
  на устройстве в домашней сети. Облачное управление — на странице
  https://eviladmins.github.io/avtomatika-ui/ (вкладка «Сеть»).</p>
 </div>
 <div class="panel"><h2>Облако (MQTT-брокер)</h2>
  <div class="row">
   <label>Брокер <input id="mqHost" style="width:170px" placeholder="srv2.clusterfly.ru"></label>
   <label>Порт (SSL) <input id="mqPort" type="number" style="width:70px" value="9992"></label>
   <label>ID устройства <input id="mqDev" style="width:100px" value="kolonna1"></label>
  </div>
  <div class="row" style="margin-top:6px">
   <label>Логин <input id="mqUser" style="width:130px"></label>
   <label>Пароль <input id="mqPass" type="password" style="width:130px"></label>
   <button class="cmd" id="mqSave">Сохранить и перезагрузить</button>
  </div>
  <p class="note">Сейчас: <b id="mqNow">—</b>. Брокер Clusterfly: устройство — SSL-порт 9992,
  морда с GitHub Pages — wss://srv2.clusterfly.ru:9994, логин/пароль — из личного кабинета.
  Пароль из устройства НЕ возвращается (защита API): пустое поле = оставить прежний.
  Темы начинаются с логина: user_XXXX/avtomatika/&lt;id&gt;/telemetry и .../cmd/
  (префикс обязателен по правилам сервиса). Настройки хранятся в памяти и копируются на SD-карту
  (пароль на карте — в обфусцированном виде).</p>
 </div>
 <div class="panel"><h2>Состояние сети</h2>
  <div class="row">
   <span>Режим: <b id="netMode">—</b></span>
   <span>IP: <b id="netIp">—</b></span>
   <span>Сигнал: <b id="netRssi">—</b></span>
  </div>
  <p class="note">AP — собственная сеть автоматики (работает всегда, http://192.168.4.1);
  AP+STA — дополнительно подключена домашняя сеть (адрес ниже, в домашней сети — http://avtomatika.local).
  Доступ из интернета — проброс порта 80 на роутере.</p>
 </div>
 <div class="panel"><h2>Собственная сеть устройства (точка доступа)</h2>
  <div class="row">
   <label>Имя сети (SSID) <input id="apSsid" style="width:160px"></label>
   <label>Пароль <input id="apPass" type="password" style="width:160px"></label>
   <button class="cmd" id="apSave">Сохранить и перезагрузить</button>
  </div>
  <p class="note">Сеть автоматики раздаётся всегда; подключаешься к ней с телефона/ноутбука
  и открываешь http://192.168.4.1. Пароль — от 8 символов (WPA2); из устройства он НЕ
  возвращается (пустое поле = оставить прежний). Новые значения применяются
  после перезагрузки, хранятся в памяти и копируются на SD-карту.</p>
 </div>
 <div class="panel"><h2>Домашняя Wi-Fi сеть (удалённое управление)</h2>
  <div class="row">
   <label>SSID <input id="wfSsid" style="width:160px"></label>
   <label>Пароль <input id="wfPass" type="password" style="width:160px"></label>
   <button class="cmd" id="wfSave">Сохранить и перезагрузить</button>
  </div>
  <p class="note">Сейчас: <b id="wfNow">—</b>. Домашняя сеть подключается дополнительно (не мешает
  собственной сети автоматики). Пароль из устройства НЕ возвращается (пустое поле = оставить
  прежний). Учётные данные хранятся в памяти и копируются на SD-карту.</p>
 </div>
 <div class="panel"><h2>Веб-морда</h2>
  <div class="row">
   <button class="cmd" id="uiUpd">Обновить морду с GitHub</button>
   <span style="font-size:.85rem;opacity:.7">Скачивает index.html из репозитория avtomatika-ui
   на SD-карту (/www/), старая версия сохраняется как index.html.bak. Нужны домашняя сеть и SD-карта.</span>
  </div>
 </div>
</section>

<!-- ===== ЖУРНАЛ ===== -->
<section id="t-log" hidden>
 <div class="panel"><h2>Журнал</h2><div id="logBox"></div></div>
</section>

<script src="https://unpkg.com/mqtt@5.10.1/dist/mqtt.min.js"></script>
<script>
"use strict";
const $=id=>document.getElementById(id);
// Локальный журнал морды: сообщения самой страницы (облако, связь и т.п.) показываются
// в панели «Журнал» ПОВЕРХ серверного журнала куба (до этого logAdd использовался, но
// не был определён — вызовы падали с ошибкой)
const LOG=[];
function logAdd(s){const t=new Date().toLocaleTimeString();LOG.unshift(t+"  "+s);if(LOG.length>50)LOG.pop();
 const b=$("logBox");if(b)b.textContent=LOG.concat((typeof ST!=="undefined"&&ST&&ST.log)||[]).join("\n");}
const f1=x=>isFinite(x)?x.toFixed(1):"—";
let ST={},filled=false,filled2=false,dsInit=false,rtdInit=false;
const dsOff=[0,0,0,0];   // порядок: ТСА, куб, вода вых.1, вода вых.2
const rtdOff=[0,0];

// --- вкладки ---
document.querySelectorAll("#tabs button").forEach(b=>b.onclick=()=>{
 document.querySelectorAll("#tabs button").forEach(x=>x.classList.remove("act"));
 b.classList.add("act");
 ["ov","valves","cal","net","log"].forEach(t=>$("t-"+t).hidden=t!==b.dataset.t);
 if(b.dataset.t==="cal")drawBind();                  // открыли «Калибровку» — рисуем таблицу привязки
});

// --- смещения DS18B20 (4 шт.: ТСА, куб, вода вых.1, вода вых.2) ---
const DSN=["ТСА","Куб","Вода вых.1","Вода вых.2"];
function drawDs(){const c=$("calDs");c.innerHTML="";
 DSN.forEach((n,i)=>{const l=document.createElement("label");l.textContent=n+" ";
  const inp=document.createElement("input");inp.type="number";inp.step="0.1";
  inp.style.width="60px";inp.value=dsOff[i].toFixed(1);inp.dataset.i=i;
  l.appendChild(inp);c.appendChild(l);});}
drawDs();
$("calDsSave").onclick=()=>{
 document.querySelectorAll("#calDs input").forEach(i=>dsOff[i.dataset.i]=+i.value||0);
 const q=dsOff.map((v,i)=>"o"+i+"="+v.toFixed(1)).join("&");
 fetch("/api/set_ds",{method:"POST",body:new URLSearchParams(q)});};

// --- смещения PT1000 (MAX31865) ---
const RTDN=["Царга 1 (верх)","Царга 2 (низ)"];
function drawRtd(){const c=$("calRtd");if(!c)return;c.innerHTML="";
 RTDN.forEach((n,i)=>{const l=document.createElement("label");l.textContent=n+" ";
  const inp=document.createElement("input");inp.type="number";inp.step="0.1";
  inp.style.width="60px";inp.value=rtdOff[i].toFixed(1);inp.dataset.i=i;
  l.appendChild(inp);c.appendChild(l);});}
if($("calRtd"))drawRtd();
if($("calRtdSave"))$("calRtdSave").onclick=()=>{
 document.querySelectorAll("#calRtd input").forEach(i=>rtdOff[i.dataset.i]=+i.value||0);
 const q=rtdOff.map((v,i)=>"o"+i+"="+v.toFixed(1)).join("&");
 fetch("/api/set_rtd",{method:"POST",body:new URLSearchParams(q)});};

// --- T-007: привязка датчиков к ролям («Привязка датчиков», /api/ds) ---
// Вид и поведение — как в демо-морде (решения Сессий 56–57): без строки
// «Не привязаны», без всплывающих подтверждений; выбранные роли применяются
// кнопкой «Сохранить» разом («один адрес — одна роль» и перестановку каналов
// PT1000 выполняет сам куб — API /api/ds_bind, /api/rtd_bind). Таблица
// перерисовывается при открытии вкладки и после сохранения; живые температуры
// обновляются текстом каждые 2 с — выбор в селекторах не сбрасывается.
function dsShort(a){return a&&a.length>12?a.slice(0,6)+"…"+a.slice(-3):a;}
let BD=null,bindMsgText="";            // последнее состояние /api/ds и текст сообщения
function bindMsg(s){bindMsgText=s;const m=$("dsBindMsg");if(m)m.textContent=s;}
function drawBind(){
 if($("t-cal").hidden)return;                     // вкладка не открыта — не дёргаем
 const tbl=$("dsBindTbl");if(!tbl)return;
 fetch("/api/ds").then(r=>r.json()).then(B=>{
  if(!B||!B.found)return;BD=B;
  let h="";
  const roleOf={};B.bind.forEach((b,i)=>{if(b.a)roleOf[b.a]=i;});
  B.bind.forEach((b,i)=>{if(b.a&&!B.found.some(f=>f.a===b.a))
   h+="<div class='row' style='color:var(--warn)'>"+DSN[i]+": привязан "+b.a+" — НЕ НАЙДЕН на шине!</div>";});
  B.found.forEach(f=>{
   const r=roleOf[f.a];
   let sel="<select data-a='"+f.a+"' "+(B.running?"disabled":"")+"><option value=''>— не привязан</option>";
   DSN.forEach((n,i)=>{sel+="<option value='"+i+"'"+(r===i?" selected":"")+">"+n+"</option>";});
   sel+="</select>";
   h+="<div class='row' style='gap:8px'><span style='flex:1 1 150px;font-size:.85rem'>"+dsShort(f.a)+"</span>"+
      "<span class='bdT' data-a='"+f.a+"' style='width:52px'>"+fmt(f.t)+"</span>"+sel+"</div>";
  });
  B.rtd.forEach((c,i)=>{
   const cr=B.rtdBind.indexOf(i);
   let sel="<select data-ch='"+i+"' "+(B.running?"disabled":"")+">";
   RTDN.forEach((n,ri)=>{sel+="<option value='"+ri+"'"+(cr===ri?" selected":"")+">"+n+"</option>";});
   sel+="</select>";
   h+="<div class='row' style='gap:8px;margin-top:6px'><span style='flex:1 1 150px;font-size:.85rem'>PT1000 · GPIO"+c.gpio+"</span>"+
      "<span class='bdT' data-ch='"+i+"' style='width:52px'>"+fmt(c.t)+"</span>"+sel+"</div>";
  });
  h+="<div class='row' style='margin-top:10px'><button class='cmd' id='bindSave'>Сохранить</button>"+
     "<span id='dsBindMsg' style='font-size:.85rem;color:var(--ok)'></span></div>";
  tbl.innerHTML=h;
  const m=$("dsBindMsg");if(m)m.textContent=bindMsgText; // сообщение не пропадает после перерисовки
  $("bindSave").onclick=bindSave;
 }).catch(()=>{});
}
// применение выбранных привязок кнопкой «Сохранить» (без всплывающих подтверждений)
function bindSave(){
 const tbl=$("dsBindTbl");if(!tbl||!BD)return;
 const jobs=[];
 tbl.querySelectorAll("select[data-a]").forEach(s=>{
  const a=s.dataset.a,v=s.value;
  if(v===""){                      // отвязка: роль остаётся пустой, читается по порядку шины
   const prev=BD.bind.findIndex(b=>b.a===a);
   if(prev>=0)jobs.push(fetch("/api/ds_bind",{method:"POST",body:new URLSearchParams("role="+prev+"&set=0")}).then(r=>r.text()));
   return;}
  const cur=BD.bind.findIndex(b=>b.a===a);
  if(cur===+v)return;              // без изменений — запрос не нужен
  jobs.push(fetch("/api/ds_bind",{method:"POST",body:new URLSearchParams("role="+v+"&addr="+a+"&set=1")}).then(r=>r.text()));
 });
 tbl.querySelectorAll("select[data-ch]").forEach(s=>{
  const ch=+s.dataset.ch,role=+s.value;
  if(BD.rtdBind[role]===ch)return; // без изменений
  jobs.push(fetch("/api/rtd_bind",{method:"POST",body:new URLSearchParams("role="+role+"&ch="+ch)}).then(r=>r.text()));
 });
 Promise.all(jobs).then(rs=>{
  const err=rs.find(t=>t!=="ok");
  drawBind();                      // перерисовка по состоянию куба — только по кнопке
  bindMsg(err?("Ошибка: "+err):"Сохранено ✓");
 }).catch(()=>bindMsg("Ошибка связи с кубом."));
}
// живые температуры: только текстом, без пересборки таблицы (не сбрасывает выбор)
function bindTemps(){
 if($("t-cal").hidden||!BD)return;
 const tbl=$("dsBindTbl");if(!tbl)return;
 fetch("/api/ds").then(r=>r.json()).then(B=>{
  if(!B||!B.found)return;BD=B;
  tbl.querySelectorAll(".bdT").forEach(sp=>{
   if(sp.dataset.a!==undefined){const f=B.found.find(x=>x.a===sp.dataset.a);if(f)sp.textContent=fmt(f.t);}
   else{const c=B.rtd[+sp.dataset.ch];if(c)sp.textContent=fmt(c.t);}
  });
 }).catch(()=>{});
}
drawBind();setInterval(bindTemps,2000);

// --- команды ---
function cmd(c){fetch("/api/cmd",{method:"POST",body:new URLSearchParams("c="+c)});}
$("qRaz").onclick=()=>cmd("razgon");$("qPause").onclick=()=>cmd("pause");
$("qStart").onclick=()=>cmd("start");$("qStop").onclick=()=>{if(!mqDevSend("estop"))cmd("stop");};
// «Снять аварию»: только локально (из облака команда запрещена — блокируется CSS-классом без cloud-allow)
const emgClear=()=>cmd("emg_clear");
$("qClear").onclick=emgClear;$("qClear2").onclick=emgClear;
document.querySelectorAll("#waterSeg button").forEach(b=>b.onclick=()=>{if(!mqDevSend("water_"+b.dataset.w))cmd("water_"+b.dataset.w);});
// T-017 (Сессия 61): ручные режимы клапанов в таблице «Клапаны отбора» — только
// локально (MQTT-whitelist облака не расширялся, решение Сессии 53). Вода №1 в
// таблице шлёт те же команды water_*, что и панель «Вода» (waterSeg).
document.querySelectorAll("#sel1Seg button").forEach(b=>b.onclick=()=>cmd("sel1_"+b.dataset.m));
document.querySelectorAll("#sel2Seg button").forEach(b=>b.onclick=()=>cmd("sel2_"+b.dataset.m));
document.querySelectorAll("#w2Seg button").forEach(b=>b.onclick=()=>cmd("w2_"+b.dataset.m));
document.querySelectorAll("#w1Seg button").forEach(b=>b.onclick=()=>{if(!mqDevSend("water_"+b.dataset.w))cmd("water_"+b.dataset.w);});
document.querySelectorAll("#pasSeg button").forEach(b=>b.onclick=()=>{
 fetch("/api/set",{method:"POST",body:new URLSearchParams("past="+(b.dataset.p=="1"?1:0))});});

// --- сохранение настроек ---
function saveSet(params){fetch("/api/set",{method:"POST",body:new URLSearchParams(params)});}
// П-5 (решение заказчика, Сессия 58): если введённая скорость выше калибровки
// клапана («Поток клапана 100%» на вкладке «Калибровка») — показываем предупреждение
// под кнопкой. Значение сохраняем: оператор предупреждён и проверяет всё перед запуском.
$("dSave").onclick=()=>{
 saveSet({period:$("dPer").value,heads:$("dH").value,hTarget:$("dVH").value,
  hpRate:$("dHP").value,body:$("dB").value,bTarget:$("dVB").value});
 const hMax=ST.hMax||0,bMax=ST.bMax||0,w=[];
 if(hMax>0&&+$("dH").value>hMax) w.push("скорость голов ("+$("dH").value+" мл/ч) выше пропускной способности узла №1 ("+hMax+" мл/ч)");
 if(hMax>0&&+$("dHP").value>hMax) w.push("скорость голов в пастеризации ("+$("dHP").value+" мл/ч) выше пропускной способности узла №1 ("+hMax+" мл/ч)");
 if(bMax>0&&+$("dB").value>bMax) w.push("скорость тела ("+$("dB").value+" мл/ч) выше пропускной способности узла №2 ("+bMax+" мл/ч)");
 const el=$("dWarn");
 if(el){el.textContent=w.length?"⚠️ "+w.join("; ")+" — проверь всё перед запуском":"";
        el.style.display=w.length?"block":"none";}
};
// ---------- Калькулятор отбора (по образцу «Самовара») ----------
// Ввод: объём сырца, крепость сырца, доли голов/хвостов от абсолютного спирта (АС),
// крепость выхода. «Рассчитать» — объёмы фракций в мл отбора (как их считает счётчик).
// «Утвердить настройки» — подставить объёмы голов и тела в «Настройки дозирования»
// и сохранить их в кубе (/api/set, NVS); оператор может скорректировать значения
// в полях дозирования вручную.
let calcHeads=0,calcBody=0; // рассчитанные объёмы, мл (0 — ещё не считали)
$("cCalc").onclick=()=>{
 const v=+$("cRaw").value,abv=+$("cAbv").value,ph=+$("cPH").value,pt=+$("cPT").value,out=+$("cOut").value;
 const el=$("cRes");
 if(!(v>0)||!(abv>0&&abv<=100)||!(out>=50&&out<=100)||!(ph>=0)||!(pt>=0)||ph+pt>=100){
  el.style.display="block";
  el.textContent="Проверьте ввод: объём сырца и крепость — больше 0, выход — 50…100%, сумма долей голов и хвостов — меньше 100%.";
  return;}
 const tas=v*abv/100;                                  // абсолютный спирт, л
 calcHeads=Math.round(tas*(ph/100)/(out/100)*1000);    // головы, мл отбора
 calcBody=Math.round(tas*(1-ph/100-pt/100)/(out/100)*1000); // тело, мл отбора
 const tails=Math.round(tas*(pt/100)/(out/100)*2*1000);      // хвосты, мл (справочно: крепость вдвое ниже)
 const rest=Math.max(0,(v-calcHeads/1000-calcBody/1000-tails/1000)*0.9).toFixed(2); // кубовый остаток, л (коэф. «Самовара»)
 el.style.display="block";
 el.innerHTML="АС: <b>"+tas.toFixed(2)+" л</b> | Головы: <b>"+calcHeads+" мл</b> | Тело: <b>"+calcBody+" мл</b> | Хвосты: <b>"+tails+" мл</b> | Кубовый остаток: <b>"+rest+" л</b>";
};
$("cApply").onclick=()=>{
 if(!calcHeads&&!calcBody){logAdd("Калькулятор отбора: сначала нажмите «Рассчитать»");return;}
 $("dVH").value=calcHeads;$("dVB").value=calcBody;
 $("dSave").onclick(); // обычное сохранение дозирования: /api/set + предупреждения
 logAdd("Калькулятор отбора: настройки утверждены — объём голов "+calcHeads+" мл, объём тела "+calcBody+" мл (скорректировать можно в «Настройках дозирования»)");
};
$("wTCtlSave").onclick=()=>saveSet({wTMax:$("wTMax").value,wTMin:$("wTMin").value});
$("dMaxSave").onclick=()=>saveSet({wMax:$("dMax").value,ppl:$("calFlow").value});
$("dTOSave").onclick=()=>saveSet({hMax:$("dHMax").value,bMax:$("dBMax").value});
// --- Wi-Fi: вкладка «Сеть» (POST /api/wifi + перезагрузка автоматики) ---
$("apSave").onclick=()=>{
 const s=$("apSsid").value,p=$("apPass").value;
 if(!s){alert("Введите имя сети автоматики");return;}
 if(p.length&&p.length<8){alert("Пароль точки доступа — минимум 8 символов");return;}
 // пароль отправляем только если введён: пустое поле = оставить прежний
 const q={apssid:s};if(p)q.appass=p;
 fetch("/api/wifi",{method:"POST",body:new URLSearchParams(q)})
 .then(r=>{ if(r.ok){alert("Сеть автоматики сохранена. Автоматика перезагружается — через ~30 секунд подключитесь к новой сети.");}
   else alert("Ошибка сохранения"); });
};
$("wfSave").onclick=()=>{
 if(!$("wfSsid").value){alert("Введите SSID домашней сети");return;}
 const q={ssid:$("wfSsid").value};if($("wfPass").value)q.pass=$("wfPass").value; // пусто = прежний пароль
 fetch("/api/wifi",{method:"POST",body:new URLSearchParams(q)})
 .then(r=>{ if(r.ok){alert("Wi-Fi сохранён. Автоматика перезагружается — подключитесь к её сети через ~30 секунд.");}
   else alert("Ошибка сохранения Wi-Fi"); });
};
// --- обновление морды с GitHub (POST /api/ui_update; скачивание идёт в фоне) ---
$("uiUpd").onclick=()=>{
 if(!confirm("Скачать свежую веб-морду из репозитория avtomatika-ui на SD-карту?"))return;
 fetch("/api/ui_update",{method:"POST"})
 .then(r=>r.ok?alert("Обновление запущено. Результат смотрите во вкладке «Журнал», затем обновите страницу (Ctrl+F5)."):r.text().then(t=>alert("Не удалось: "+t)));
};
// --- источник управления: локально / облако (выбор в браузере + на кубе) ---
// Куб хранит источник сам (поле "ctl" в /api/status, сохраняется в NVS): морда при
// переключении шлёт команду ctl_cloud/ctl_local, а при загрузке сверяется с кубом
// (решение заказчика 2026-12-30). Встроенная морда всегда открыта из локальной
// сети куба — команда идёт прямо на куб через /api/cmd.
let lastCtlSend=0;                    // время последней ручной смены: 3 с не даём статусу «откатить» селектор
function applySrc(){
 document.body.dataset.src=localStorage.getItem("src")||"local";
 document.querySelectorAll('input[name="src"]').forEach(x=>x.checked=(x.value===document.body.dataset.src));
}
document.querySelectorAll('input[name="src"]').forEach(x=>x.onchange=()=>{
 localStorage.setItem("src",x.value);applySrc();
 lastCtlSend=Date.now();
 cmd(x.value==="cloud"?"ctl_cloud":"ctl_local");   // сообщить кубу выбранный источник
 if(x.value==="cloud"){mqDevConnect();
  alert("Режим «Облако»: активны аварийный стоп, клапан воды и переключение источника управления.");}
 else mqDevDisconnect();
});
applySrc();
// --- облако (MQTT): встроенная морда сама подключается к брокеру в режиме «Облако» ---
// Адрес/логин берутся из /api/status (введены во вкладке «Сеть» на устройстве).
// Пароль брокера из /api/status НЕ приходит (защита API) — оператор вводит его
// один раз; хранится в sessionStorage браузера до закрытия вкладки.
let mqDev=null,mqDevPass=sessionStorage.getItem("mqPass")||"";
function mqDevConnect(){
 if(typeof mqtt==="undefined"){alert("Не загрузилась библиотека mqtt.js (нужен интернет на этом устройстве)");return;}
 if(!ST.mqHost){alert("Сначала задайте брокер выше («Облако (MQTT-брокер)») и сохраните");return;}
 if(!mqDevPass){mqDevPass=prompt("Пароль MQTT-брокера (из личного кабинета Clusterfly):")||"";
  if(mqDevPass)sessionStorage.setItem("mqPass",mqDevPass);
  if(!mqDevPass){logAdd("Облако: без пароля брокера подключение невозможно");return;}}
 if(mqDev)mqDev.end(true);
 mqDev=mqtt.connect("wss://"+ST.mqHost+":"+(ST.mqPort||9994)+"/mqtt",
  {username:ST.mqUser||undefined,password:mqDevPass||undefined,
   clientId:(ST.mqUser||"user")+"_avtomatika_ui_"+Math.random().toString(16).slice(2),reconnectPeriod:5000});
 mqDev.on("connect",()=>{logAdd("Облако: морда подключена к "+ST.mqHost);
  mqDev.subscribe((ST.mqUser||"user")+"/avtomatika/"+(ST.mqDev||"kolonna1")+"/telemetry");});
 mqDev.on("message",(topic,payload)=>{
  try{const t=JSON.parse(payload.toString());Object.assign(ST,t);render();}catch(e){}
  if(ST.alarm)logAdd("ОБЛАКО: ТРЕВОГА — "+(ST.alarmMsg||""));});
 mqDev.on("close",()=>{logAdd("Облако: связь потеряна, переподключение...");});
 mqDev.on("error",e=>{logAdd("Облако: ошибка — "+e.message);});
}
function mqDevDisconnect(){if(mqDev){mqDev.end(true);mqDev=null;}}
function mqDevSend(cmd){                // true — команда ушла в облако
 if(document.body.dataset.src==="cloud"&&mqDev&&mqDev.connected){
  mqDev.publish((ST.mqUser||"user")+"/avtomatika/"+(ST.mqDev||"kolonna1")+"/cmd/"+cmd,"1");
  logAdd("Облако: команда "+cmd);return true;}
 if(document.body.dataset.src==="cloud"&&!mqDev)
  logAdd("Облако не подключено — команда не отправлена");
 return false;}
// --- облако (MQTT): сохранение настроек брокера (POST /api/mqtt + перезагрузка) ---
// пароль отправляется только если введён (пустое поле = оставить прежний)
$("mqSave").onclick=()=>{
 const q={host:$("mqHost").value,port:$("mqPort").value||9992,dev:$("mqDev").value||"kolonna1",
  user:$("mqUser").value};
 if($("mqPass").value)q.pass=$("mqPass").value;
 fetch("/api/mqtt",{method:"POST",body:new URLSearchParams(q)})
 .then(r=>{ if(r.ok)alert("Настройки облака сохранены. Автоматика перезагружается (~30 секунд).");
   else alert("Ошибка сохранения настроек MQTT"); });
};

// --- отрисовка статуса ---
function fmt(t){return t>0?t.toFixed(1):"—";}
function render(){
 $("alarmBadge").style.display=ST.alarm?"":"none";
 $("clk").textContent=ST.time||"";
 $("sdInd").textContent=ST.sd?(ST.ui=="sd"?"SD·UI":"SD"):"SD ✕";
 $("wifiInd").textContent=(ST.wifi=="ap+sta"?"Wi-Fi: ":"AP «"+(ST.ap||"Avtomatika-RC")+"»: ")+(ST.ip||"");
 $("netMode").textContent=ST.wifi=="ap+sta"?"AP + домашняя сеть":"AP (только собственная сеть)";
 $("netIp").textContent=ST.ip||"—";
 $("netRssi").textContent=ST.wifi=="ap+sta"?((ST.rssi||0)+" дБм"):"—";
 $("wfNow").textContent=ST.wifi=="ap+sta"?("подключена к домашней сети, IP "+ST.ip+", http://avtomatika.local"):("не подключена — доступ через собственную сеть автоматики");
 $("mqNow").textContent=(ST.mqHost?"брокер "+ST.mqHost+":"+ST.mqPort+", id "+ST.mqDev:"не настроен")+", "+(ST.mqtt?"подключён":"нет связи");
 if(!filled&&ST.mqHost!==undefined){$("mqHost").value=ST.mqHost||"";$("mqPort").value=ST.mqPort||9992;
  $("mqUser").value=ST.mqUser||"";$("mqDev").value=ST.mqDev||"kolonna1";}
 $("vCube").textContent=fmt(ST.cube);$("vTs1").textContent=fmt(ST.tsarga);
 $("vTs2").textContent=fmt(ST.steam);$("vTca").textContent=fmt(ST.tca);
 $("vW1").textContent=fmt(ST.water1);$("vW2").textContent=fmt(ST.water2);
 $("vP").textContent=f1(ST.press);
 $("vPow").textContent=ST.pzem===false?"нет связи":Math.round(ST.power||0);
 $("vEn").textContent=(ST.energy||0).toFixed(2);$("vWL").textContent=f1(ST.volW);
 $("vFlow").textContent=f1(ST.flow);
 // протечка (лента KonNaD, периметр основания, GPIO14)
 $("vLeak").textContent=ST.leak1===undefined?"—":(ST.leak1?"ВОДА!":"сухо");
 $("cLeak").className="card"+(ST.leak1?" warn":"");
 $("stRaz").textContent=ST.razgon?"ВКЛ":"выкл";$("stPau").textContent=ST.pause?"ВКЛ":"выкл";
 $("selPh").textContent=ST.selPhase=="HEADS"?"Головы":ST.selPhase=="BODY"?"Тело":"—";
 // отбор: три строки (основные головы / пастеризация / тело)
 $("rhRate").textContent=Math.round(ST.hRate||0);
 $("rhValve").textContent=(ST.selPhase=="HEADS"&&ST.vHeads)?"ОТКРЫТ":"закрыт";
 $("rhVol").textContent=Math.round(ST.volHead||0)+(ST.hTarget>0?" / "+Math.round(ST.hTarget)+" мл":" мл");
 $("rpRate").textContent=ST.past?Math.round(ST.pRate||0):"—";
 $("rpValve").textContent=(ST.past&&ST.selPhase=="BODY"&&ST.vHeads)?"ОТКРЫТ":"закрыт";
 $("rpVol").textContent=ST.past?Math.round(ST.volPast||0)+" мл (паст.)":"—";
 $("rbRate").textContent=Math.round(ST.bRate||0);
 $("rbValve").textContent=(ST.selPhase=="BODY"&&ST.vBody)?"ОТКРЫТ":"закрыт";
 $("rbVol").textContent=Math.round(ST.volBody||0)+(ST.bTarget>0?" / "+Math.round(ST.bTarget)+" мл":" мл");
 // клапаны и дозы
 $("cl1").textContent=ST.vHeads?"ОТКРЫТ":"закрыт";
 const d1=ST.selPhase=="HEADS"?(ST.hRate||0)/(ST.hMax||6000):
          (ST.past&&ST.selPhase=="BODY")?(ST.pRate||0)/(ST.hMax||6000):0;
 $("cd1").textContent=Math.round(Math.min(1,d1)*100)+"%";
 $("cl2").textContent=ST.vBody?"ОТКРЫТ":"закрыт";
 const d2=ST.selPhase=="BODY"?(ST.bRate||0)/(ST.bMax||6000):0;
 $("cd2").textContent=Math.round(Math.min(1,d2)*100)+"%";
 // T-017: состояния воды в таблице «Клапаны отбора» (НО: питание = ЗАКРЫТ)
 $("clW").textContent=ST.wPower?"ЗАКРЫТ (питание)":"ОТКРЫТ (без питания)";
 $("clW2").textContent=ST.w2Power?"ЗАКРЫТ (питание)":"ОТКРЫТ (без питания)";
 // сегменты
 document.querySelectorAll("#pasSeg button").forEach(b=>b.setAttribute("aria-checked",
  (b.dataset.p=="1")==ST.past?"true":"false"));
 document.querySelectorAll("#waterSeg button, #w1Seg button").forEach(b=>b.setAttribute("aria-checked",
  b.dataset.w===ST.wMode?"true":"false"));
 // T-017: ручные режимы клапанов (m1/m2/w2Mode из /api/status)
 [["sel1Seg",ST.m1],["sel2Seg",ST.m2],["w2Seg",ST.w2Mode]].forEach(([id,v])=>
  document.querySelectorAll("#"+id+" button").forEach(b=>
   b.setAttribute("aria-checked",b.dataset.m===(v||"auto")?"true":"false")));
 $("waterHint").textContent=ST.wMode=="auto"?"термостат":"ручное";
 // клапан воды (НО)
 $("wCtlT").textContent=f1(Math.max(ST.water1||0,ST.water2||0));
 $("wCtlState").textContent=ST.wPower?"ВКЛ — клапан ЗАКРЫТ":"ВЫКЛ — клапан ОТКРЫТ";
 $("wCtlState").style.color=ST.wPower?"var(--warn)":"var(--ok)";
 // клапан воды №2 (НО, GPIO47): перекрытие при проливе/«Аварийном стопе» до «Снять аварию»
 $("w2State").textContent=ST.w2Power?"ЗАКРЫТ — вода перекрыта":"ОТКРЫТ";
 $("w2State").style.color=ST.w2Power?"var(--warn)":"var(--ok)";
 // настройки — заполняются один раз (дальше их правит оператор).
 // Пароли не предзаполняются: устройство их не отдаёт (пустое поле = оставить прежний)
 if(!filled&&ST.apSsid!==undefined){
  $("apSsid").value=ST.apSsid;
  $("wfSsid").value=ST.staSsid||"";
  filled=true;}
 if(!filled2&&ST.hRate!==undefined){
  $("dPer").value=ST.period||10;$("dH").value=ST.hRate;$("dHP").value=ST.pRate||50;
  $("dB").value=ST.bRate||2500;$("dVH").value=ST.hTarget||0;$("dVB").value=ST.bTarget||0;
  $("calFlow").value=ST.ppl||450;$("dMax").value=ST.wMax||6000;
  $("dHMax").value=ST.hMax||6000;$("dBMax").value=ST.bMax||6000;
  $("wTMax").value=ST.wTMax||26;$("wTMin").value=ST.wTMin||24;
  filled=true;}
 // смещения DS18B20 — из NVS контроллера, один раз
 if(!dsInit&&ST.dsOff){for(let i=0;i<4;i++)dsOff[i]=ST.dsOff[i]||0;drawDs();dsInit=true;}
 // смещения PT1000 (MAX31865) — из NVS контроллера, один раз
 if(!rtdInit&&ST.rtdOff){for(let i=0;i<2;i++)rtdOff[i]=ST.rtdOff[i]||0;drawRtd();rtdInit=true;}
 $("calFlowV").textContent=f1(ST.flow);$("calPv").textContent=f1(ST.press);
 $("calPwV").textContent=Math.round(ST.power||0);$("calEnV").textContent=(ST.energy||0).toFixed(2);
 // журнал: локальные сообщения морды сверху, серверный журнал куба после них
 $("logBox").textContent=LOG.concat(ST.log||[]).join("\n");
}
async function poll(){
 try{const r=await fetch("/api/status");ST=await r.json();render();
  lastOk=Date.now();connArmed=true; // данные пришли — связь есть
  // куб — источник истины по режиму управления: если селектор разошёлся с кубом
  // (например, авария по связи вернула куб в «Локально»), селектор подтягивается
  if(ST.ctl&&ST.ctl!==document.body.dataset.src&&Date.now()-lastCtlSend>3000){
   localStorage.setItem("src",ST.ctl);applySrc();
   logAdd("Куб сообщил источник управления: "+(ST.ctl==="cloud"?"Облако":"Локально"));}
 }catch(e){}
}
// Слежение за связью с кубом (решение заказчика): если данные с куба не приходят
// дольше 30 секунд — красная плашка поверх страницы и звуковой сигнал; при
// восстановлении связи плашка гаснет и звук прекращается. Контроль включается
// только после первого успешного опроса — на пустой странице ложных тревог нет.
let lastOk=0,connArmed=false,connLost=false,connBeep=null,connActx=null;
document.addEventListener("pointerdown",()=>{try{connActx=connActx||new (window.AudioContext||window.webkitAudioContext)();}catch(e){}},{once:true});
function connBeepOnce(){ // короткий гудок; звук открывается после первого касания страницы (политика браузеров)
 if(!connActx)return;try{const o=connActx.createOscillator(),g=connActx.createGain();
  o.type="sine";o.frequency.value=880;g.gain.value=.15;o.connect(g);g.connect(connActx.destination);
  o.start();o.stop(connActx.currentTime+.4);}catch(e){}}
function connClear(){connLost=false;const w=$("connWarn");if(w)w.hidden=true;
 if(connBeep){clearInterval(connBeep);connBeep=null;}}
setInterval(()=>{ // проверка каждую секунду
 if(!connArmed){connClear();return;} // опрос ещё ни разу не прошёл — контроль не вооружён
 const lost=Date.now()-lastOk>30000; // 30 секунд без данных
 if(lost&&!connLost){connLost=true;const w=$("connWarn");if(w)w.hidden=false;
  logAdd("ОБРЫВ СВЯЗИ С АВТОМАТИКОЙ — данные не обновляются более 30 с");
  connBeepOnce();connBeep=setInterval(connBeepOnce,3000);} // гудок раз в 3 секунды, пока тишина
 if(!lost&&connLost)connClear();},1000);
poll();setInterval(poll,2000);
</script></body></html>)HTML";

#!/usr/bin/env python3
"""Build a self-contained interactive Monster Rancher 2 encyclopedia."""
import base64
import io
import json
import os
import sys

from PIL import Image

TEMPLATE = r'''<!doctype html>
<html lang="es">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<meta name="theme-color" content="#07141d">
<meta name="description" content="Los 408 monstruos y variaciones de Monster Rancher 2 con sus modelos 3D de PlayStation.">
<title>Monster Rancher 2 · Enciclopedia 3D</title>
<style>
:root{color-scheme:dark;--bg:#07131c;--panel:#0d202b;--panel2:#102a36;--line:#21434e;--text:#edf5f3;--muted:#94adb3;--gold:#f0d48a;--teal:#67d1cd;--enemy:#e895a4;--special:#e7c777;--shadow:0 18px 50px #0005}
*{box-sizing:border-box}html{scroll-behavior:smooth}body{margin:0;background:var(--bg);color:var(--text);font-family:Inter,ui-sans-serif,system-ui,-apple-system,"Segoe UI",sans-serif}button,input,select{font:inherit}button,a,input,select{-webkit-tap-highlight-color:transparent}button{cursor:pointer}a{color:inherit}.wrap{width:min(1520px,calc(100% - 48px));margin-inline:auto}.hero{position:relative;overflow:hidden;border-bottom:1px solid #24444b;background:radial-gradient(circle at 84% 10%,#17646a55,transparent 35%),radial-gradient(circle at 8% 100%,#55451944,transparent 32%),linear-gradient(135deg,#0b2530,#07141d 70%)}.hero:before{content:"";position:absolute;inset:0;opacity:.12;background-image:linear-gradient(#8bd3d311 1px,transparent 1px),linear-gradient(90deg,#8bd3d311 1px,transparent 1px);background-size:44px 44px;mask-image:linear-gradient(to right,#000,transparent 75%)}.hero-inner{position:relative;padding:58px 0 34px}.eyebrow{display:flex;align-items:center;gap:9px;color:var(--teal);font-size:12px;font-weight:800;letter-spacing:.16em;text-transform:uppercase}.eyebrow:before{content:"";width:25px;height:2px;background:currentColor}.hero-row{display:flex;align-items:end;justify-content:space-between;gap:28px;margin-top:14px}h1{margin:0;font-size:clamp(38px,6vw,76px);line-height:.98;letter-spacing:-.055em;font-weight:850}h1 span{color:var(--gold)}.subtitle{max-width:690px;margin:18px 0 0;color:#b6c9cc;font-size:clamp(15px,2vw,19px);line-height:1.55}.png-link{display:inline-flex;align-items:center;gap:9px;flex:none;padding:12px 16px;border:1px solid #537078;border-radius:10px;text-decoration:none;color:#d7e5e5;font-size:14px;font-weight:700;background:#ffffff08;transition:.2s}.png-link:hover{border-color:var(--gold);color:var(--gold);transform:translateY(-2px)}.stats{display:flex;flex-wrap:wrap;gap:34px;margin-top:35px}.stat{display:flex;align-items:baseline;gap:8px}.stat strong{font-size:25px;color:var(--gold)}.stat span{font-size:13px;color:var(--muted)}.toolbar-shell{position:sticky;top:0;z-index:20;background:#07131cee;backdrop-filter:blur(18px);border-bottom:1px solid var(--line)}.toolbar{display:grid;grid-template-columns:minmax(220px,1.6fr) repeat(4,minmax(130px,1fr)) auto;gap:10px;padding-block:15px}.field{position:relative;display:flex;flex-direction:column;justify-content:center;min-width:0}.field>span{position:absolute;z-index:1;top:6px;left:13px;color:#77969e;font-size:9px;font-weight:800;letter-spacing:.12em;text-transform:uppercase;pointer-events:none}.field input,.field select{width:100%;height:52px;border:1px solid #294b57;border-radius:9px;background:#0d222d;color:var(--text);outline:none;transition:border-color .15s,box-shadow .15s}.field select{appearance:none;padding:18px 32px 4px 12px;background-image:linear-gradient(45deg,transparent 50%,#8ba8ad 50%),linear-gradient(135deg,#8ba8ad 50%,transparent 50%);background-position:calc(100% - 16px) 24px,calc(100% - 11px) 24px;background-size:5px 5px;background-repeat:no-repeat}.field input{padding:17px 12px 3px 39px}.search-icon{position:absolute;left:14px;top:20px;width:16px;height:16px;border:2px solid #78969d;border-radius:50%;pointer-events:none}.search-icon:after{content:"";position:absolute;width:6px;height:2px;background:#78969d;right:-5px;bottom:-2px;transform:rotate(45deg)}.field input:focus,.field select:focus{border-color:var(--teal);box-shadow:0 0 0 3px #67d1cd18}.reset{align-self:end;height:52px;padding:0 15px;border:1px solid #35535c;border-radius:9px;background:transparent;color:#a9bec2;font-weight:700}.reset:hover{color:var(--gold);border-color:var(--gold)}main{padding:28px 0 60px;min-height:60vh}.results{display:flex;align-items:center;justify-content:space-between;gap:20px;margin-bottom:20px}.results p{margin:0;color:var(--muted);font-size:14px}.results strong{color:var(--text)}.results-hint{font-size:12px!important}.grid{display:grid;grid-template-columns:repeat(auto-fill,minmax(220px,1fr));gap:17px}.card{min-width:0;border:1px solid var(--line);border-radius:15px;background:linear-gradient(155deg,#102a35,#0b1d27);overflow:hidden;box-shadow:0 1px 0 #ffffff05;transition:transform .18s,border-color .18s,box-shadow .18s}.card:hover{transform:translateY(-4px);border-color:#5a999b;box-shadow:var(--shadow)}.card.special{border-color:#625637}.card.enemy{border-color:#64404b}.card[hidden]{display:none}.card-button{display:block;width:100%;height:100%;padding:0;border:0;background:none;color:inherit;text-align:left}.visual{position:relative;display:grid;place-items:center;height:245px;padding:9px;background:radial-gradient(circle at 50% 65%,#17414a33,transparent 65%)}.visual img{display:block;max-width:100%;width:100%;height:100%;object-fit:contain;border-radius:9px;filter:drop-shadow(0 8px 10px #0003);transition:transform .2s}.card:hover .visual img{transform:scale(1.025)}.number{position:absolute;top:16px;left:16px;padding:5px 8px;border:1px solid #52717a99;border-radius:6px;background:#07141dda;color:#b6d7d8;font:700 11px/1 ui-monospace,SFMono-Regular,Consolas,monospace;letter-spacing:.05em}.kind{position:absolute;top:16px;right:16px;padding:5px 7px;border-radius:5px;background:#07141ddd;color:var(--special);font-size:9px;font-weight:850;letter-spacing:.08em;text-transform:uppercase}.enemy .kind{color:var(--enemy)}.card-copy{padding:4px 16px 17px}.card h2{margin:0 0 7px;font-size:18px;line-height:1.2;letter-spacing:-.02em;overflow-wrap:anywhere}.breed{margin:0;color:var(--muted);font-size:12px;white-space:nowrap;overflow:hidden;text-overflow:ellipsis}.empty{padding:70px 20px;text-align:center;border:1px dashed var(--line);border-radius:16px}.empty h2{margin:0 0 10px}.empty p{color:var(--muted)}footer{border-top:1px solid var(--line);padding:26px 0 35px;color:#769098;font-size:12px;line-height:1.7}.footer-inner{display:flex;justify-content:space-between;gap:30px}footer a{color:#a5c5c8;text-underline-offset:3px}dialog{width:min(980px,calc(100% - 32px));max-height:calc(100dvh - 40px);padding:0;border:1px solid #3c626b;border-radius:20px;background:#0b1d27;color:var(--text);box-shadow:0 35px 100px #000b;overflow:auto}dialog::backdrop{background:#02080ddd;backdrop-filter:blur(7px)}.dialog-shell{position:relative;display:grid;grid-template-columns:1.25fr 1fr;min-height:520px}.dialog-visual{display:grid;place-items:center;min-height:480px;padding:25px;background:radial-gradient(circle at 50% 55%,#1b5a60,#0b1d27 72%)}.dialog-visual img{display:block;width:100%;height:min(68vh,650px);max-width:100%;object-fit:contain;border-radius:12px;filter:drop-shadow(0 18px 20px #0005)}.dialog-copy{display:flex;flex-direction:column;padding:55px 34px 30px}.dialog-number{color:var(--teal);font:800 13px/1 ui-monospace,SFMono-Regular,Consolas,monospace;letter-spacing:.13em}.dialog-copy h2{margin:13px 0 10px;font-size:clamp(30px,5vw,46px);line-height:1.04;letter-spacing:-.045em}.dialog-breed{margin:0 0 28px;color:var(--gold);font-size:17px}.details{display:grid;grid-template-columns:1fr 1fr;gap:20px;margin:0}.details div{border-top:1px solid var(--line);padding-top:11px}.details dt{color:var(--muted);font-size:10px;font-weight:800;letter-spacing:.1em;text-transform:uppercase}.details dd{margin:5px 0 0;font-size:15px}.dialog-note{margin:28px 0;padding:15px;border-left:2px solid var(--teal);background:#ffffff04;color:#9db7bc;font-size:13px;line-height:1.55}.dialog-nav{display:flex;gap:10px;margin-top:auto}.nav-button,.close{border:1px solid #3c5c66;background:#102832;color:#d9e8e8}.nav-button{flex:1;padding:12px;border-radius:9px;font-weight:750}.nav-button:hover{border-color:var(--teal);color:var(--teal)}.close{position:absolute;z-index:2;top:14px;right:14px;width:38px;height:38px;border-radius:50%;font-size:24px;line-height:1}.close:hover{color:var(--gold);border-color:var(--gold)}body:has(dialog[open]){overflow:hidden}:focus-visible{outline:3px solid var(--gold);outline-offset:3px}
@media(min-width:1700px){.grid{grid-template-columns:repeat(6,1fr)}}
@media(max-width:1100px){.toolbar{grid-template-columns:1.5fr repeat(2,1fr)}.toolbar .field:nth-child(4),.toolbar .field:nth-child(5){grid-row:2}.reset{grid-row:2}.dialog-shell{grid-template-columns:1fr 1fr}}
@media(max-width:720px){.toolbar-shell{position:static}.wrap{width:min(100% - 24px,1520px)}.hero-inner{padding:38px 0 25px}.hero-row{display:block}.png-link{margin-top:22px}.stats{gap:15px 24px;margin-top:26px}.stat strong{font-size:21px}.toolbar{grid-template-columns:1fr 1fr;gap:8px}.toolbar .field:first-child{grid-column:1/-1}.toolbar .field:nth-child(4),.toolbar .field:nth-child(5){grid-row:auto}.reset{grid-row:auto}.grid{grid-template-columns:repeat(2,minmax(0,1fr));gap:10px}.visual{height:190px;padding:6px}.number{top:11px;left:11px}.kind{top:11px;right:11px}.card-copy{padding:3px 11px 13px}.card h2{font-size:16px}.breed{font-size:11px}.results-hint{display:none}.dialog-shell{display:block;min-height:0}.dialog-visual{min-height:0;height:42vh;padding:18px}.dialog-visual img{max-height:100%;width:100%;height:100%}.dialog-copy{padding:27px 22px 22px}.dialog-copy h2{font-size:35px}.dialog-breed{margin-bottom:20px}.dialog-note{margin:20px 0}.footer-inner{display:block}}
@media(max-width:390px){.toolbar{grid-template-columns:1fr}.toolbar .field:first-child{grid-column:auto}.visual{height:160px}.kind{display:none}.card h2{font-size:14px}.stats{gap:12px 18px}.stat span{font-size:11px}}
@media(prefers-reduced-motion:reduce){*{scroll-behavior:auto!important;transition:none!important}}
</style>
</head>
<body>
<header class="hero">
 <div class="wrap hero-inner">
  <div class="eyebrow">Archivo PlayStation · 1999</div>
  <div class="hero-row">
   <div><h1>Monster Rancher <span>2</span></h1><p class="subtitle">La enciclopedia visual completa. Explora los modelos 3D originales, sus variaciones de color y cada combinación de especie.</p></div>
   <a class="png-link" href="Monster_Rancher_2_Todos_los_Monstruos.png" download>Descargar lámina PNG <span aria-hidden="true">↓</span></a>
  </div>
  <div class="stats" aria-label="Resumen">
   <div class="stat"><strong>408</strong><span>monstruos</span></div><div class="stat"><strong>38</strong><span>especies</span></div><div class="stat"><strong>391</strong><span>obtenibles</span></div><div class="stat"><strong>17</strong><span>enemigos</span></div>
  </div>
 </div>
</header>
<div class="toolbar-shell">
 <div class="wrap toolbar" role="search" aria-label="Filtros de la enciclopedia">
  <label class="field"><span>Buscar</span><i class="search-icon" aria-hidden="true"></i><input id="search" type="search" placeholder="Nombre, número o raza…" autocomplete="off"></label>
  <label class="field"><span>Especie</span><select id="species"><option value="">Todas</option></select></label>
  <label class="field"><span>Subespecie</span><select id="sub"><option value="">Todas</option></select></label>
  <label class="field"><span>Tipo</span><select id="kind"><option value="">Todos</option><option value="normal">Estándar</option><option value="special">Subespecie ???</option><option value="enemy">Enemigos</option></select></label>
  <label class="field"><span>Orden</span><select id="sort"><option value="number">Número</option><option value="name">Nombre</option><option value="species">Especie</option></select></label>
  <button class="reset" id="reset" type="button">Limpiar</button>
 </div>
</div>
<main class="wrap">
 <div class="results"><p id="result-count" role="status"></p><p class="results-hint">Pulsa una tarjeta para ampliar el modelo · ← → para navegar</p></div>
 <section class="grid" id="grid" aria-label="Monstruos"></section>
 <div class="empty" id="empty" hidden><h2>No hay coincidencias</h2><p>Prueba otro nombre o elimina alguno de los filtros.</p></div>
</main>
<footer><div class="wrap footer-inner"><span>Monster Rancher 2 © Tecmo. Recurso de fans sin afiliación.<br>Los renders y los nombres pertenecen a sus respectivos autores.</span><span>Catálogo: <a href="https://monster-rancher.fandom.com/wiki/Monster_Rancher_2_Encyclopedia" target="_blank" rel="noreferrer">Monster Rancher Wiki</a><br>HTML autónomo · Imágenes incrustadas · Funciona sin conexión</span></div></footer>
<dialog id="monster-dialog" aria-labelledby="dialog-name">
 <div class="dialog-shell">
  <button class="close" id="close" type="button" aria-label="Cerrar">×</button>
  <div class="dialog-visual"><img id="dialog-image" alt=""></div>
  <div class="dialog-copy">
   <div class="dialog-number" id="dialog-number"></div><h2 id="dialog-name"></h2><p class="dialog-breed" id="dialog-breed"></p>
   <dl class="details"><div><dt>Especie</dt><dd id="dialog-species"></dd></div><div><dt>Subespecie</dt><dd id="dialog-sub"></dd></div><div><dt>Clasificación</dt><dd id="dialog-kind"></dd></div><div><dt>Enciclopedia</dt><dd id="dialog-entry"></dd></div></dl>
   <p class="dialog-note" id="dialog-note"></p>
   <div class="dialog-nav"><button class="nav-button" id="previous" type="button">← Anterior</button><button class="nav-button" id="next" type="button">Siguiente →</button></div>
  </div>
 </div>
</dialog>
<script id="monster-data" type="application/json">__DATA__</script>
<script>
"use strict";
const monsters=JSON.parse(document.getElementById("monster-data").textContent);
const grid=document.getElementById("grid"),empty=document.getElementById("empty"),count=document.getElementById("result-count");
const search=document.getElementById("search"),species=document.getElementById("species"),sub=document.getElementById("sub"),kind=document.getElementById("kind"),sort=document.getElementById("sort");
const dialog=document.getElementById("monster-dialog"),cards=new Map(),numberFormat=new Intl.NumberFormat("es-ES");
const kindNames={normal:"Estándar",special:"Subespecie ???",enemy:"Enemigo"};
const normalize=value=>value.toString().normalize("NFD").replace(/[\u0300-\u036f]/g,"").toLowerCase();
const collator=new Intl.Collator("es",{sensitivity:"base"});
const byNumber=(a,b)=>a.number-b.number;
const unique=key=>[...new Set(monsters.map(m=>m[key]))];
function options(select,values,sortValues=false){const sorted=sortValues?[...values].sort(collator.compare):values;for(const value of sorted){const option=document.createElement("option");option.value=value;option.textContent=value;select.append(option)}}
options(species,unique("species"));options(sub,unique("sub"),true);
function cardFor(m){
 const article=document.createElement("article");article.className=`card ${m.kind}`;article.dataset.number=m.number;
 const button=document.createElement("button");button.className="card-button";button.type="button";button.setAttribute("aria-label",`${m.name}, ${m.species} / ${m.sub}. Ampliar ficha`);
 const visual=document.createElement("div");visual.className="visual";
 const image=document.createElement("img");image.src=m.image;image.alt=`Modelo 3D de ${m.name}`;image.loading="lazy";image.decoding="async";image.width=m.width;image.height=m.height;
 const number=document.createElement("span");number.className="number";number.textContent=`#${String(m.number).padStart(3,"0")}`;visual.append(image,number);
 if(m.kind!=="normal"){const badge=document.createElement("span");badge.className="kind";badge.textContent=m.kind==="enemy"?"Enemigo":"???";visual.append(badge)}
 const copy=document.createElement("div");copy.className="card-copy";const title=document.createElement("h2");title.textContent=m.name;const breed=document.createElement("p");breed.className="breed";breed.textContent=`${m.species} / ${m.sub}`;copy.append(title,breed);button.append(visual,copy);article.append(button);cards.set(m.number,article);return article;
}
for(const m of monsters)grid.append(cardFor(m));
let visible=[...monsters],current=0;
function apply(){
 const query=normalize(search.value.trim());
 visible=monsters.filter(m=>(!query||normalize(`${m.number} ${String(m.number).padStart(3,"0")} ${m.name} ${m.species} ${m.sub}`).includes(query))&&(!species.value||m.species===species.value)&&(!sub.value||m.sub===sub.value)&&(!kind.value||m.kind===kind.value));
 visible.sort(sort.value==="name"?(a,b)=>collator.compare(a.name,b.name)||byNumber(a,b):sort.value==="species"?(a,b)=>collator.compare(a.species,b.species)||byNumber(a,b):byNumber);
 const shown=new Set(visible.map(m=>m.number));for(const m of monsters)cards.get(m.number).hidden=!shown.has(m.number);for(const m of visible)grid.append(cards.get(m.number));
 count.innerHTML=`<strong>${numberFormat.format(visible.length)}</strong> de ${monsters.length} monstruos`;empty.hidden=visible.length!==0;grid.hidden=visible.length===0;
}
function fillDialog(m){
 document.getElementById("dialog-image").src=m.image;document.getElementById("dialog-image").alt=`Modelo 3D ampliado de ${m.name}`;
 document.getElementById("dialog-number").textContent=`EXPEDIENTE #${String(m.number).padStart(3,"0")}`;document.getElementById("dialog-name").textContent=m.name;document.getElementById("dialog-breed").textContent=`${m.species} / ${m.sub}`;
 document.getElementById("dialog-species").textContent=m.species;document.getElementById("dialog-sub").textContent=m.sub;document.getElementById("dialog-kind").textContent=kindNames[m.kind];document.getElementById("dialog-entry").textContent=`${m.number} de 408`;
 document.getElementById("dialog-note").textContent=m.kind==="enemy"?"Variante exclusiva de enemigos. Aparece al final de la enciclopedia y no se genera como un monstruo estándar.":m.sub==="???"?"Variante especial de subespecie desconocida, disponible únicamente mediante discos o eventos concretos.":`Variante de ${m.species} con sangre de ${m.sub}. La subespecie modifica el aspecto y las características de la forma principal.`;
}
function openMonster(number){current=Math.max(0,visible.findIndex(m=>m.number===number));fillDialog(visible[current]);if(!dialog.open)dialog.showModal()}
function move(step){if(!visible.length)return;current=(current+step+visible.length)%visible.length;fillDialog(visible[current])}
grid.addEventListener("click",event=>{const card=event.target.closest(".card");if(card)openMonster(Number(card.dataset.number))});
for(const control of [species,sub,kind,sort])control.addEventListener("change",apply);search.addEventListener("input",apply);
document.getElementById("reset").addEventListener("click",()=>{search.value="";species.value="";sub.value="";kind.value="";sort.value="number";apply();search.focus()});
document.getElementById("close").addEventListener("click",()=>dialog.close());document.getElementById("previous").addEventListener("click",()=>move(-1));document.getElementById("next").addEventListener("click",()=>move(1));
dialog.addEventListener("click",event=>{if(event.target===dialog)dialog.close()});dialog.addEventListener("keydown",event=>{if(event.key==="ArrowLeft"){event.preventDefault();move(-1)}else if(event.key==="ArrowRight"){event.preventDefault();move(1)}});
apply();
</script>
</body>
</html>
'''


def image_data(path):
    with Image.open(path) as source:
        image = source.convert("RGB")
        output = io.BytesIO()
        image.save(output, format="WEBP", quality=88, method=6)
        return "data:image/webp;base64," + base64.b64encode(output.getvalue()).decode("ascii")


def build(work_dir, destination):
    with open(os.path.join(work_dir, "catalog.json"), encoding="utf-8") as source:
        monsters = json.load(source)
    for index, monster in enumerate(monsters, 1):
        monster["image"] = image_data(os.path.join(work_dir, monster["local"]))
        for key in ("candidates", "file", "local", "page", "section"):
            monster.pop(key, None)
        if index % 50 == 0 or index == len(monsters):
            print("Embedded %d/%d images" % (index, len(monsters)), flush=True)
    data = json.dumps(monsters, ensure_ascii=False, separators=(",", ":"))
    data = data.replace("</", "<\\/").replace("\u2028", "\\u2028").replace("\u2029", "\\u2029")
    page = TEMPLATE.replace("__DATA__", data)
    with open(destination, "w", encoding="utf-8", newline="\n") as output:
        output.write(page)
    print("Saved %s (%d monsters, %.1f MB)" % (destination, len(monsters), len(page.encode("utf-8")) / 1000000))


if __name__ == "__main__":
    if len(sys.argv) != 3:
        sys.exit("usage: python -m tools.mr2_monster_html <work-dir> <out.html>")
    build(sys.argv[1], sys.argv[2])

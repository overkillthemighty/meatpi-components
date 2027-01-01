/* web_ui_v2: the Add-ons page as an on-demand chunk (2026-12-18).
   Loaded by index.html's PAGES.addons stub from /ui/addons.js (embedded,
   gzipped; web_ui_v2/CMakeLists.txt minifies it with rjsmin) the first time
   the page opens. A classic script: it shares the page's global scope (h,
   page, card, banner, api, tryGet, toast, modal, confirmModal) and registers
   PAGES.__addons.
   API (addon_manager): GET /api/addons {addons:[{id,version,state,reason,
   detail,crashes,disabled_by,crashes_in_a_row,disabled_flag}],leftover_settings:[{id,bytes}]};
   DELETE /api/addons/<id>?settings=keep|delete;
   DELETE /api/addons/<id>/settings;
   POST /api/addons/install (2026-12-29: the body is a .wca package, raw;
   {installed,version,name,upgrade,from,settings,restart_needed});
   POST /api/addons/<id>/disable and /enable (2026-12-24: {id,state,
   restart_needed}); POST /api/addons/<id>/restart (2026-12-29: one add-on
   stops and starts again with its settings read again; {id,state,
   restart_needed:false}). Errors come back as {"error":"..."}.
   2026-12-28: a Settings button on each row opens the add-on's settings page
   (addons_settings.js, loaded on demand: GET /api/addons/<id>/ui).
   2026-12-30: add-on updates (addon_update: GET /api/addon_update, a 404 when the
   firmware has no such component: then nothing of this shows). The chunk
   addons_update.js draws them: the header line with Check now, an Update button,
   release notes and reasons on each row, the progress of a job, the restart
   banner, and the permission dialog. This page asks for the snapshot, repaints
   every 2 s while a job runs and hands the pieces over.
   Text goes in through h() as text nodes, so ids are never parsed as HTML. */
(()=>{
const size=n=>n>=1024?(n/1024).toFixed(1)+" KB":n+" bytes";
const enc=encodeURIComponent;
const cap=s=>s.charAt(0).toUpperCase()+s.slice(1);
/* what a row says about its add-on's state (a recovery hold, state
   "skipped", reads differently from a disable) */
const stateText=a=>{
  const s=a.state,n=a.crashes||0;
  if(s==="running")return "Running";
  if(s==="removed")return "Uninstalled, gone after a restart";
  if(s==="skipped")return "Held back by recovery mode";
  if(s==="enabled")return "Enabled, starts after a restart";
  if(s==="disabled"){
    if(a.disabled_by==="restart")return "Stopped after crashes; back after a restart";
    if(a.disabled_by!=="crashes")return "Disabled by you";
    const k=a.crashes_in_a_row||n;
    return "Disabled after "+k+(k===1?" crash":" crashes")+" in a row"+
      (a.reason?": "+a.reason:"");
  }
  if(s==="crashed")return "Crashed"+(a.reason?": "+a.reason:"")+", restarting";
  if(s==="invalid")return "Refused at start"+(a.detail?": "+a.detail:"");
  return cap(s||"?");
};
/* the settings page of one add-on (2026-12-28): its own route, #/addons/<id>, so the
   menu and the Back button of the browser work; returns the page's cleanup */
const openSettings=async(view,id)=>{
  if(!PAGES.__addonsettings)await loadScript("/ui/addons_settings.js");
  if(!PAGES.__addonsettings){
    toast("The settings page could not be loaded. Reload the page and try again.","err");
    return null;
  }
  let d;
  try{d=await api("/api/addons");}
  catch(e){d={addons:[]};}
  const a=(d.addons||[]).find(x=>x.id===id);
  if(!a){
    page(view,null,"Add-ons","").append(banner("warn","alert",
      "No add-on named "+id+" is installed. ",h("a",{href:"#/addons"},"Back to the list")));
    return null;
  }
  let stop=null;
  const o={back:()=>{location.hash="#/addons";},stateText:stateText(a),
    reopen:async()=>{stop=await PAGES.__addonsettings(view,a,o);}};
  stop=await PAGES.__addonsettings(view,a,o);
  return ()=>{if(stop)stop();};
};
PAGES.__addons=async(view,sub)=>{
  if(sub)return openSettings(view,decodeURIComponent(sub));
  /* 2026-12-29: Install add-on: a .wca package (a tar of manifest.json, ui.json
     and .be files). The device checks all of it before it changes anything. */
  const pick=h("input",{type:"file",accept:".wca",style:"display:none"});
  const instBtn=h("button",{class:"btn pri",title:"Install an add-on from a .wca package",
    onclick:()=>pick.click()},"Install add-on");
  const p=page(view,null,"Add-ons","Installed add-ons, and settings left behind by removed ones",
    [instBtn,pick]);
  const msg=h("div",{});
  const top=h("div",{});
  const box=h("div",{});
  p.append(top,msg,box);
  let upd=null,U=null,tm=null;    /* the update snapshot (null: no such component) and its chunk */
  const fail=e=>toast(e.message||"The request failed","err");
  const doInstall=async(f)=>{
    instBtn.disabled=true;instBtn.textContent="Installing\u2026";
    msg.replaceChildren();
    try{
      const r=await api("/api/addons/install",{method:"POST",
        headers:{"Content-Type":"application/octet-stream"},body:await f.arrayBuffer()});
      const nm=r.name||r.installed;
      await paint();
      modal({title:r.upgrade?nm+" updated from "+(r.from||"?")+" to "+r.version:
          nm+" "+r.version+" installed",
        body:"It starts after a restart.",
        actions:[{label:"Later"},{label:"Restart now",kind:"pri",fn:()=>restartNow()}]});
    }catch(e){
      msg.replaceChildren(banner("crit","alert",e.message||"The install failed"));
    }
    instBtn.disabled=false;instBtn.textContent="Install add-on";
  };
  pick.onchange=()=>{
    const f=pick.files[0];
    pick.value="";
    if(!f)return;
    modal({title:"Install "+f.name+"?",
      body:"The WiCAN checks the package before it changes anything. "+
        "An add-on that is already installed keeps its settings and saved data.",
      actions:[{label:"Cancel"},{label:"Install",kind:"pri",fn:()=>doInstall(f)}]});
  };
  const act=async(path,okMsg)=>{
    try{await api(path,{method:"DELETE"});toast(okMsg,"ok");}catch(e){fail(e);}
    await paint();
  };
  /* 2026-12-30: the manifest's name (GET /api/addons sends it; the id without one) */
  const nm=a=>a.name||a.id;
  const toggle=async(a,on)=>{
    try{
      await api("/api/addons/"+enc(a.id)+(on?"/enable":"/disable"),{method:"POST"});
      toast(on?nm(a)+" enabled; it starts after a restart":nm(a)+" disabled","ok");
    }catch(e){fail(e);}
    await paint();
  };
  const restartOne=async(a)=>{
    try{
      await api("/api/addons/"+enc(a.id)+"/restart",{method:"POST"});
      toast(nm(a)+" restarted with its saved settings","ok");
    }catch(e){fail(e);}
    await paint();
  };
  const ask=(a)=>modal({title:"Uninstall "+nm(a)+"?",
    body:"Keep its settings if you may install it again later. Delete them to remove every trace. "+
      "Either way the add-on stops now.",
    actions:[{label:"Cancel"},
      {label:"Uninstall, keep settings",
       fn:()=>act("/api/addons/"+enc(a.id)+"?settings=keep",nm(a)+" uninstalled")},
      {label:"Uninstall, delete settings",kind:"danger",
       fn:()=>act("/api/addons/"+enc(a.id)+"?settings=delete",
         nm(a)+" uninstalled, settings deleted")}]});
  const askLeft=async(l)=>{
    const ok=await confirmModal("The saved settings of "+l.id+" ("+size(l.bytes)+
      ") will be deleted for good.","Delete saved settings?");
    if(ok)await act("/api/addons/"+enc(l.id)+"/settings","Settings of "+l.id+" deleted");
  };
  const updItem=a=>upd&&(upd.installed||[]).find(x=>x.id===a.id);
  const buttons=a=>{
    if(a.state==="removed")return "";
    const ui=updItem(a);
    /* a stop until the next boot (restart) is not a lasting disable: Disable
       makes it one; a refused add-on has nothing to disable */
    const off=a.state==="disabled"&&a.disabled_by!=="restart";
    /* a refused add-on has nothing to disable, but a flag left on its folder
       can be cleared (the list says so: disabled_flag) */
    const bad=a.state==="invalid";
    return h("div",{style:"display:flex;gap:6px;justify-content:flex-end"},
      ui?U.updateButton(ui,upd,cx):"",
      bad&&!a.disabled_flag?"":h("button",{class:"btn sm",
        title:off||bad?"Let it start again after a restart":
          "Stop it and keep it off, also after a restart. Its files and settings stay.",
        onclick:()=>toggle(a,off||bad)},off||bad?"Enable":"Disable"),
      /* 2026-12-29: the engine says (GET /api/addons restartable) */
      a.restartable?
        h("button",{class:"btn sm",
          title:"Stop this add-on and start it again with its saved settings",
          onclick:()=>restartOne(a)},"Restart"):"",
      a.state==="invalid"?"":h("button",{class:"btn sm",
        title:"Change this add-on's settings",
        onclick:()=>{location.hash="#/addons/"+enc(a.id);}},"Settings"),
      h("button",{class:"btn sm danger",title:"Remove it from this device",
        onclick:()=>ask(a)},"Uninstall"));
  };
  const cx={paint:()=>paint(),fail};
  async function paint(){
    clearTimeout(tm);
    upd=await tryGet("/api/addon_update");
    if(upd&&!PAGES.__addonupd)await loadScript("/ui/addons_update.js");
    U=PAGES.__addonupd||null;
    if(!U)upd=null;
    top.replaceChildren(...(upd?[U.header(upd,cx),U.restartBanner(upd,cx)]:[]).filter(Boolean));
    /* a job runs: ask again in 2 s, for as long as this page is on screen */
    if(upd&&upd.job&&upd.job.active)tm=setTimeout(()=>{if(document.body.contains(box))paint();},2000);
    let d;
    try{d=await api("/api/addons");}
    catch(e){box.replaceChildren(banner("crit","alert",
      "The add-on list could not be read: "+e.message+". Reload the page to try again."));return;}
    if(!d||!Array.isArray(d.addons)){box.replaceChildren(banner("crit","alert",
      "The add-on list could not be read. Reload the page to try again."));return;}
    const list=d.addons;
    /* 2026-12-28: the add-ons share one Bluetooth scan; say who hears it */
    const scanners=list.filter(x=>x.ble&&x.ble.scanning).length;
    const bleText=a=>a.ble&&a.ble.scanning?
      "Bluetooth: scanning"+(scanners>1?" (shared with "+(scanners-1)+")":""):"";
    const rows=list.map(a=>h("tr",{},h("td",{},nm(a),
        nm(a)!==a.id?h("div",{class:"help"},a.id):""),h("td",{},a.version||""),
      h("td",{title:a.detail||""},stateText(a),
        bleText(a)?h("div",{class:"help"},bleText(a)):"",
        ...(updItem(a)?U.note(updItem(a),upd,cx):[])),h("td",{},buttons(a))));
    /* 2026-12-28: the findings of the combination check (block, warn, info) */
    const lvl={block:["crit","alert"],warn:["warn","alert"],info:["info","info"]};
    const checks=(d.ble_check||[]).map(c=>banner((lvl[c.level]||lvl.info)[0],
      (lvl[c.level]||lvl.info)[1],c.text));
    const kids=[...checks,card("Installed add-ons","zap",list.length?h("table",{class:"tbl"},
      h("thead",{},h("tr",{},h("th",{},"Add-on"),h("th",{},"Version"),
        h("th",{},"State"),h("th",{},""))),
      h("tbody",{},...rows)):h("p",{class:"help"},"No add-ons are installed."),
      h("p",{class:"help",style:"color:var(--text-2);font-size:13px;margin-top:12px"},
        "A newly installed add-on shows here after a restart."))];
    const left=d.leftover_settings||[];
    if(left.length)kids.push(card("Saved settings with no add-on","harddrive",
      h("p",{class:"help"},"These settings belong to an add-on that is not installed."),
      h("table",{class:"tbl"},h("tbody",{},...left.map(l=>h("tr",{},h("td",{},l.id),
        h("td",{},size(l.bytes)),
        h("td",{},h("button",{class:"btn sm danger",onclick:()=>askLeft(l)},"Delete"))))))));
    box.replaceChildren(...kids);
  }
  await paint();
  return null;
};
})();

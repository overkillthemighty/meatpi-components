/* web_ui_v2: an add-on's settings page (2026-12-28), an on-demand chunk loaded by
   addons.js (/ui/addons_settings.js) when Settings is pressed. A classic script:
   it shares the page's global scope (h, ic, page, card, banner, chip, api, tryGet,
   toast, confirmModal, restartNow, loadScript, loading) and registers
   PAGES.__addonsettings(view, addon, {back, reopen, stateText}) -> stop():
   the page's cleanup (route() calls it), which also drops window.leaveGuard.
   Reads GET /api/addons/<id>/ui (the add-on's ui.json: addon_manager README,
   "The settings page (ui.json)"; 404 = none, the page then lists the schema's
   fields by key), GET /api/settings/addon_<id> (values) and its /schema (types
   and limits). Save sends the WHOLE section (a PUT replaces it: GET, merge,
   PUT); the add-on reads its settings at its start, so the page then offers
   to restart the add-on (2026-12-29: POST /api/addons/<id>/restart, when its
   list says `restartable`), else to restart the WiCAN, which is
   also the fallback when the add-on's restart is refused. The field kinds are
   in addons_fields.js (loaded when this opens). */
(()=>{
const enc=encodeURIComponent;
const CSS=`
.as-chips{display:flex;flex-wrap:wrap;gap:6px}
.as-chips:empty{display:none}
.as-chips .chip{padding:4px 6px 4px 11px}
.as-x{border:none;background:none;color:inherit;cursor:pointer;font-size:16px;
  line-height:1;padding:0 4px}
.as-sug{display:flex;flex-wrap:wrap;gap:6px;align-items:center;margin:6px 0}
.as-sug:empty{display:none}
.as-chips+.as-sug+input{margin-top:2px}
.as-err{color:var(--danger);font-weight:600}
.as-err:empty{display:none}
.frow.as-bad input,.frow.as-bad select{border-color:var(--danger)}
.as-rows td{padding:6px 8px}
.as-rows input{min-width:96px}
.as-status{display:flex;flex-wrap:wrap;gap:8px;align-items:center}
.as-intro{color:var(--text-2);font-size:13.5px;margin:0 0 10px}
.as-adv{margin:4px 0 14px}
.as-pick{display:flex;flex-wrap:wrap;gap:4px 12px;align-items:center;width:100%;
  text-align:left;margin-top:6px}
.as-pick .help{font-family:var(--mono)}
`;
const once=()=>{
  if(document.getElementById("as-css"))return;
  document.head.append(h("style",{id:"as-css"},CSS));
};
const SKIP=new Set(["degraded","pending_reboot"]);
const clone=o=>JSON.parse(JSON.stringify(o));
/* the fields of the schema in order, as a settings page of their own */
const plain=props=>({groups:[{title:"Settings",
  fields:Object.keys(props).map(key=>({key}))}]});
const kindOf=(fd,pr)=>fd.kind||(pr.format==="ble_device"?"ble_device":
  pr.type==="boolean"?"toggle":
  (pr.type==="integer"||pr.type==="number")?"number":"text");
/* {"key":k,"equals":v} or {"key":k,"not":v} against the values */
const shows=(w,vals)=>{
  if(!w||typeof w!=="object"||!("key" in w))return true;
  if("equals" in w)return vals[w.key]===w.equals;
  if("not" in w)return vals[w.key]!==w.not;
  return true;
};
const getList=async(path,pick)=>{
  try{return pick(await api(path))||[];}
  catch(e){console.warn("ui: "+path+": "+e.message);return [];}
};

PAGES.__addonsettings=async(view,a,o)=>{
  once();
  const id=a.id,sec="addon_"+id;
  const msg=h("div",{});
  const body=h("div",{},loading());
  let dirty=()=>false;
  const backBtn=h("button",{class:"btn",onclick:async()=>{
    if(dirty()&&!await confirmModal("Leave without saving? Your changes will be lost.",
      "Unsaved changes"))return;
    stop();o.back();}},"Back to add-ons");
  const saveBtn=h("button",{class:"btn pri",disabled:true},"Save");
  const discBtn=h("button",{class:"btn",disabled:true},"Discard changes");
  const nm=a.name||id;
  const p=page(view,null,nm+" settings",nm!==id?"Add-on id: "+id:"Settings of this add-on",
    [backBtn,discBtn,saveBtn]);
  p.append(msg,body);

  /* leaving with unsaved changes: the tab, and any other page (route() in index.html
     awaits window.leaveGuard; false = stay) */
  const warn=e=>{if(dirty()){e.preventDefault();e.returnValue="";}};
  const guard=async()=>!dirty()||confirmModal(
    "Leave without saving? Your changes will be lost.","Unsaved changes");
  const timer={t:0},onStop=[];
  function stop(){
    window.removeEventListener("beforeunload",warn);
    if(window.leaveGuard===guard)window.leaveGuard=null;
    clearInterval(timer.t);
    for(const fn of onStop)fn();       /* 2026-12-31: e.g. a Bluetooth search ends */
  }
  window.addEventListener("beforeunload",warn);
  window.leaveGuard=guard;

  const T=window.ADDON_FIELDS||(await loadScript("/ui/addons_fields.js"),window.ADDON_FIELDS);
  if(!T){
    body.replaceChildren(banner("crit","alert","The settings form could not be loaded. "+
      "Reload the page to try again."));
    return stop;
  }
  let ui=null,vals,schema;
  try{
    [vals,schema]=await Promise.all([api("/api/settings/"+sec),
      api("/api/settings/"+sec+"/schema")]);
  }catch(e){
    body.replaceChildren(banner(e.status===404?"warn":"crit","alert",
      e.status===404?"This add-on has no settings to show yet. Enable it and restart the "+
        "WiCAN, then open this page again.":"The settings could not be read: "+e.message+
        ". Reload the page to try again."));
    return stop;
  }
  for(const k of SKIP)delete vals[k];
  try{ui=await api("/api/addons/"+enc(id)+"/ui");}
  catch(e){
    if(e.status!==404)msg.append(banner("warn","alert",
      "The settings page of this add-on could not be read ("+e.message+
      "). Its settings are listed as they are stored."));
  }
  const props=(schema&&schema.properties)||{};
  if(!ui||ui.ui!==1||!Array.isArray(ui.groups)){
    if(ui)console.warn("ui.json of "+id+": not version 1, ignored");
    ui=plain(props);
  }

  /* ---- the context the field kinds work with ---- */
  let orig=JSON.stringify(vals),ready=false;
  const cx={id,vals,props,rows:{},hooks:[],fields:[],onStop,
    set(k,v){vals[k]=v;cx.change(k);},
    change(k){
      if(!ready)return;
      for(const f of cx.fields)if(f.keys.includes(k)&&f.clear)f.clear();
      cx.hooks.forEach(fn=>fn());sync();
    },
    scripts:(()=>{let pr;return()=>pr||(pr=getList("/api/scripts",
      d=>(d.scripts||[]).map(s=>s.name)));})(),
    autopid:(()=>{let pr;return()=>pr||(pr=getList("/api/autopid",
      d=>(d.params||[]).map(x=>({name:x.name,unit:x.unit||""}))));})()};
  dirty=()=>JSON.stringify(vals)!==orig;

  /* ---- build ---- */
  const entries=[];                    /* {el, show_if, group} */
  const groups=[];
  const status=h("div",{class:"as-status"});
  const mk=fd=>{
    if(!fd||typeof fd!=="object")return null;
    if(fd.kind==="rows"){
      const ks=Array.isArray(fd.keys)?fd.keys.filter(k=>props[k]):[];
      if(!ks.length||!Array.isArray(fd.columns)||!fd.columns.length){
        console.warn("ui.json of "+id+": a rows field needs keys and columns");return null;}
      return T.kinds.rows(cx,{...fd,keys:ks});
    }
    const pr=props[fd.key];
    if(!pr){console.warn("ui.json of "+id+": no setting named "+fd.key);return null;}
    const kind=kindOf(fd,pr);
    if(!T.kinds[kind]||!T.fits(kind,pr.type)){
      console.warn("ui.json of "+id+": kind "+kind+" does not fit "+fd.key);return null;}
    if(kind==="choice"&&!fd.choices&&!fd.choices_from){
      console.warn("ui.json of "+id+": "+fd.key+" has no choices");return null;}
    return T.kinds[kind](cx,fd,pr);
  };
  for(const g of ui.groups){
    if(!g||!Array.isArray(g.fields))continue;
    const fs=[];
    for(const fd of g.fields){
      const f=mk(fd);
      if(!f)continue;
      f.show_if=fd.show_if;cx.fields.push(f);fs.push(f);
      if(f.sync)cx.hooks.push(f.sync);
    }
    if(!fs.length)continue;
    const c=card(String(g.title||""),null,
      g.intro?h("p",{class:"as-intro"},String(g.intro)):null,...fs.map(f=>f.el));
    groups.push({el:c,show_if:g.show_if,adv:!!g.advanced,fs});
  }
  const normal=groups.filter(g=>!g.adv),adv=groups.filter(g=>g.adv);
  const advBox=h("div",{style:"display:none"},
    ...adv.map(g=>h("div",{style:"margin-bottom:14px"},g.el)));
  const advBtn=h("button",{class:"btn sm gh as-adv",type:"button"},ic("down")," Show advanced");
  const openAdv=on=>{
    advBox.style.display=on?"":"none";
    advBtn.replaceChildren(ic(on?"up":"down"),on?" Hide advanced":" Show advanced");
  };
  advBtn.onclick=()=>openAdv(advBox.style.display==="none");
  const sync=()=>{
    for(const g of groups){
      const on=shows(g.show_if,vals);
      g.el.style.display=on?"":"none";
      g.on=on;
      for(const f of g.fs)f.el.style.display=(on&&shows(f.show_if,vals))?"":"none";
    }
    saveBtn.disabled=discBtn.disabled=!dirty();
  };
  const top=[];
  if(ui.intro)top.push(h("p",{class:"as-intro"},String(ui.intro)));
  top.push(status);
  body.replaceChildren(card(null,null,...top),...normal.map(g=>g.el),
    adv.length?advBtn:null,advBox);
  ready=true;
  if(a.state==="disabled"||a.disabled_flag)
    msg.append(banner("info","alert","This add-on is off. You can still change its "+
      "settings; they apply when it is enabled and the WiCAN restarts."));
  sync();

  /* ---- the status line ---- */
  const declared=a.statuses||[];
  const paintStatus=async()=>{
    const live=await tryGet("/api/events/status");
    const byId=new Map((Array.isArray(live)?live:[]).map(s=>[s.id,s]));
    const kids=[chip(o.stateText||a.state,a.state==="running"?"ok":"")];
    for(const s of declared){
      const l=byId.get(s.id);
      kids.push(chip(s.label||s.id,(l?l.ready:s.ready)?"ok":""));
    }
    status.replaceChildren(...kids);
    if(!view.contains(status))stop();
  };
  await paintStatus();
  if(view.contains(status))timer.t=setInterval(paintStatus,5000);

  /* ---- save ---- */
  const errorsOf=()=>{
    let bad=0,first=null;
    for(const f of cx.fields){
      const g=groups.find(x=>x.fs.includes(f));
      if(!(g.on!==false&&shows(f.show_if,vals)))continue;
      const n=f.validate();
      if(n&&!first)first=f;
      bad+=n;
    }
    return {bad,first};
  };
  const showFirst=f=>{
    const g=groups.find(x=>x.fs.includes(f));
    if(g&&g.adv)openAdv(true);
    f.el.scrollIntoView({block:"center",behavior:"smooth"});
  };
  /* 2026-12-29: the engine's answer when the page was opened */
  const restartable=!!a.restartable;
  const wicanBtn=(lbl)=>h("button",{class:"btn sm",style:"margin-left:8px",onclick:async()=>{
    if(await confirmModal("Restart the WiCAN now? It is back in about 15 seconds.",
      "Restart"))await restartNow();}},lbl||"Restart the WiCAN");
  const saved=()=>{
    if(!restartable)return banner("info","check",h("b",{},"Saved. "),
      "Restart the WiCAN to apply. ",wicanBtn());
    const btn=h("button",{class:"btn sm",style:"margin-left:8px"},"Restart "+nm);
    btn.onclick=async()=>{
      btn.disabled=true;
      try{
        await api("/api/addons/"+enc(id)+"/restart",{method:"POST"});
        msg.replaceChildren(banner("info","check",nm+" restarted with the new settings."));
      }catch(e){
        msg.replaceChildren(banner("crit","alert",
          (e.message||"The add-on did not restart")+" ",wicanBtn("Restart the WiCAN")));
      }
    };
    return banner("info","check",h("b",{},"Saved. "),
      "Restart "+nm+" to use the new settings. ",btn);
  };
  const save=async()=>{
    msg.replaceChildren();
    const {bad,first}=errorsOf();
    if(bad){
      msg.append(banner("crit","alert","Fix the "+(bad===1?"field":bad+" fields")+
        " marked in red, then save again."));
      showFirst(first);return;
    }
    saveBtn.disabled=true;
    try{
      /* the section is replaced by a PUT: take the stored one, put the edits on it */
      const fresh=await api("/api/settings/"+sec),was=JSON.parse(orig),out={};
      for(const k of SKIP)delete fresh[k];
      Object.assign(out,fresh);
      for(const k of Object.keys(vals))
        if(JSON.stringify(vals[k])!==JSON.stringify(was[k]))out[k]=vals[k];
      await api("/api/settings/"+sec,{method:"PUT",body:out});
      orig=JSON.stringify(vals);
      if(typeof refreshSettingsList==="function")refreshSettingsList();
      msg.replaceChildren(saved());
      toast("Saved","ok");
    }catch(e){
      const m=/^([A-Za-z0-9_]+):\s*(.*)$/.exec(e.message||"");
      const f=m&&cx.fields.find(x=>x.keys.includes(m[1]));
      const g=f&&groups.find(x=>x.fs.includes(f));
      const hidden=f&&(g.on===false||!shows(f.show_if,vals));
      if(f&&!hidden){f.showErr(m[1],m[2]);showFirst(f);
        msg.append(banner("crit","alert","The WiCAN did not accept one field. "+
          "Fix it and save again."));}
      else if(f)msg.append(banner("crit","alert","Not saved: "+f.label+": "+m[2]+
        ". That field is hidden now; turn on what shows it, fix it and save again."));
      else msg.append(banner("crit","alert","Not saved: "+(e.message||"the request failed")+
        ". Try again."));
    }
    sync();
  };
  saveBtn.onclick=save;
  discBtn.onclick=async()=>{
    if(await confirmModal("Throw away your changes?","Discard changes")){
      stop();o.reopen();}};
  return stop;
};
})();

/* web_ui_v2: the Add-ons page as an on-demand chunk (2026-12-18).
   Loaded by index.html's PAGES.addons stub from /ui/addons.js (embedded,
   gzipped; web_ui_v2/CMakeLists.txt minifies it with rjsmin) the first time
   the page opens. A classic script: it shares the page's global scope (h,
   page, card, banner, api, tryGet, toast, modal) and registers PAGES.__addons.
   API (addon_manager): GET /api/addons {addons:[{id,version,state}],
   leftover_settings:[{id,bytes}]}; DELETE /api/addons/<id>?settings=keep|delete;
   DELETE /api/addons/<id>/settings. Errors come back as {"error":"..."}.
   Text goes in through h() as text nodes, so ids are never parsed as HTML. */
(()=>{
const size=n=>n>=1024?(n/1024).toFixed(1)+" KB":n+" bytes";
const enc=encodeURIComponent;
PAGES.__addons=async(view)=>{
  const p=page(view,null,"Add-ons","Installed add-ons, and settings left behind by removed ones");
  const box=h("div",{});
  p.append(box);
  const fail=e=>toast(e.message||"The request failed","err");
  const act=async(path,okMsg)=>{
    try{await api(path,{method:"DELETE"});toast(okMsg,"ok");}catch(e){fail(e);}
    await paint();
  };
  const ask=(a)=>modal({title:"Uninstall "+a.id+"?",
    body:"Keep its settings if you may install it again later. Delete them to remove every trace.",
    actions:[{label:"Cancel"},
      {label:"Uninstall, keep settings",
       fn:()=>act("/api/addons/"+enc(a.id)+"?settings=keep",a.id+" uninstalled")},
      {label:"Uninstall, delete settings",kind:"danger",
       fn:()=>act("/api/addons/"+enc(a.id)+"?settings=delete",
         a.id+" uninstalled, settings deleted")}]});
  const askLeft=async(l)=>{
    const ok=await confirmModal("The saved settings of "+l.id+" ("+size(l.bytes)+
      ") will be deleted for good.","Delete saved settings?");
    if(ok)await act("/api/addons/"+enc(l.id)+"/settings","Settings of "+l.id+" deleted");
  };
  async function paint(){
    let d;
    try{d=await api("/api/addons");}
    catch(e){box.replaceChildren(banner("crit","alert",
      "The add-on list could not be read: "+e.message));return;}
    const list=d.addons||[];
    const rows=list.map(a=>h("tr",{},h("td",{},a.id),h("td",{},a.version||""),h("td",{},a.state),
      h("td",{},a.state==="removed"?"Removed, gone after restart":
        h("button",{class:"btn sm danger",onclick:()=>ask(a)},"Uninstall"))));
    const kids=[card("Installed add-ons","zap",list.length?h("table",{class:"tbl"},
      h("thead",{},h("tr",{},h("th",{},"Add-on"),h("th",{},"Version"),
        h("th",{},"State"),h("th",{},""))),
      h("tbody",{},...rows)):h("p",{class:"help"},"No add-ons are installed."))];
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

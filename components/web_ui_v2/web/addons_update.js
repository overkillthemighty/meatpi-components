/* web_ui_v2: add-on updates on the Add-ons page, an on-demand chunk (2026-12-30).
   Loaded by addons.js from /ui/addons_update.js (embedded, gzipped; the build
   minifies it with rjsmin) when the device answers GET /api/addon_update (a
   firmware without the component answers 404 and the page shows nothing of
   this). A classic script: it shares the page's global scope (h, api, toast,
   modal, banner, card, loadScript, restartNow) and registers PAGES.__addonupd.
   API (addon_update/HTTP_API.md): GET /api/addon_update (the snapshot, never
   fetches); POST /api/addon_update/check; POST /api/addon_update/install
   {id,version,confirm_permissions}; POST /api/addon_update/abort. A refusal
   comes back as {"error":"<sentence>","code":"<snake>"}, with `added` (the
   permissions to confirm) for the code needs_confirm_permissions; api() puts
   the whole answer on the error as e.data.
   What it draws for addons.js: the header line (when the list was read, Check
   now), the restart banner after an install, and for each installed add-on the
   Update button, the notes link, the progress of its job and the reasons it
   has no update. The permission dialog is here too: every permission an update
   adds, with one plain sentence each, and "Install and allow", which sends the
   list back as confirm_permissions. Text goes in through h() as text nodes. */
(()=>{
const UPD="/api/addon_update";
/* what each permission lets an add-on do (addon_manager README, "Permissions") */
const PERM={
  "serial":"Use any USB serial device plugged into the WiCAN.",
  "values.read":"Read every value the WiCAN has, including the car's position.",
  "events.read":"Read the WiCAN's events. Nothing uses this yet.",
  "store":"Keep a small file of its own on the WiCAN.",
  "secrets":"Read stored secrets. Nothing uses this yet.",
  "logger":"Write numbers into the data logger's recording.",
  "sd":"Keep files in a folder of its own on the SD card.",
  "ble.state":"See whether Bluetooth is on and connected.",
  "ble.scan":"Listen for nearby Bluetooth devices, and see whether Bluetooth is on.",
  "ble.connect":"Connect to a Bluetooth device and read and write it, and see whether Bluetooth is on.",
  "ble.connect:picked":"Connect to the Bluetooth devices you pick in its settings, and read and write them.",
  "usb.info":"See what is plugged into the USB port: its IDs, type, name and connections. It cannot open or use the device.",
  "publish":"Put its own numbers among the car's values, where the dashboard, Home Assistant, MQTT, the logger and rules see them."
};
const permText=n=>{
  if(PERM[n])return PERM[n];
  const m=/^serial:([0-9a-f]{1,4}):([0-9a-f]{1,4})$/i.exec(n);
  if(m)return "Use the USB serial device "+m[1]+":"+m[2]+", and no other.";
  return "Use \""+n+"\" (this page has no description for it).";
};
const CODE={
  busy:"another add-on update is running",busy_firmware:"a firmware update or upload is running",
  no_network:"the WiCAN is not online",cellular_blocked:"downloads wait for WiFi, and the WiCAN is on the mobile connection",
  no_source:"no release list address is set",not_https:"the release list address is plain http, and updates need https",
  no_list:"the release list has no add-ons",no_manifest:"the release list has not been read yet: press Check now",
  unknown_addon:"the add-on is not in the release list",unknown_version:"the release list has no such version",
  not_visible:"that version is not on the selected channel",yanked:"that version was withdrawn",
  up_to_date:"there is no newer version",needs_firmware:"it needs a newer firmware",
  needs_confirm_permissions:"the new permissions need your confirmation",downgrade:"that is an older version",
  no_memory:"not enough free memory for the package",insufficient_ram:"not enough free memory right now",
  fetch_failed:"the release server could not be reached",truncated:"the download broke off",
  too_large:"the release list is too big",list_invalid:"the release list is not valid",
  list_wrong_device:"the release list is for another device",bad_url:"the release list address is not valid",
  size_mismatch:"the file is not the size the release list says",sha256_mismatch:"the download did not match its checksum",
  sha256_unavailable:"the checksum could not be computed",install_refused:"the add-on installer refused the package",
  package_mismatch:"the package is not the release the list describes",aborted:"cancelled",
  changed:"the add-on was changed by something else while the update was fetched",
  cert_expired:"the server's certificate has expired, or WiCAN's clock runs ahead",
  cert_future:"the server's certificate is not valid yet by WiCAN's clock",
  cert_name:"the server's certificate is for another name",
  cert_untrusted:"the server's certificate is not signed by an authority WiCAN trusts",
  cert:"the server's certificate was not accepted"};
const codeText=(c,detail)=>{
  const m=/^http_(\d+)$/.exec(c||"");
  const t=m?"the server answered HTTP "+m[1]:(CODE[c]||c||"unknown error");
  return c==="install_refused"&&detail?t+": "+detail:t;
};
const JOB={checking:"Checking the release list",downloading:"Downloading",verifying:"Checking the download",
  installing:"Installing",installed:"Installed",failed:"Failed",aborted:"Cancelled"};
const ago=s=>s==null?"":s<90?s+" s ago":s<5400?Math.round(s/60)+" min ago":s<172800?Math.round(s/3600)+" h ago":Math.round(s/86400)+" d ago";
const dismissed=new Set();      /* job ids whose restart banner said Later */
let cx=null;                    /* the page's {paint,fail}, set by each call */

async function post(path,body){return api(UPD+path,{method:"POST",body:body||{}});}

/* the notes come from the release server into the browser (like the firmware's): the
   device only names their address. The renderer is the firmware card's. */
async function notes(url,version){
  if(!PAGES.__fwupdate)await loadScript("/ui/fwupdate.js");
  if(PAGES.__fwupdate&&PAGES.__fwupdate.notesModal)return PAGES.__fwupdate.notesModal(url,version,"addon");
  window.open(url,"_blank");
}

/* the permission dialog: what the update adds, then Install and allow. `added` is the
   list the user confirms; the device checks it against what the release adds. */
function dialog(it,added,go){
  const l=it.latest||{};
  const name=it.name||it.id;
  const r=l.resources;
  const kb=n=>n>=1024?Math.round(n/102.4)/10+" MB":n+" KB";
  /* sections with a label and a rule (2026-12-31, Jeff: the parts ran together) */
  const sec=(t,first)=>h("div",{class:"subhead",style:first?"margin-top:6px":""},t);
  const list=items=>h("ul",{style:"padding-left:18px;line-height:1.5;margin:4px 0"},...items);
  const what=[h("p",{},h("b",{},name),": "+it.installed+" to "+l.version),
    sec("What's new",true),h("p",{},l.summary||"No summary for this version.")];
  if(added.length)what.push(sec(added.length===1?"Asks for a new permission":"Asks for "+added.length+" new permissions"),
    list(added.map(n=>h("li",{},permText(n)," ",h("code",{class:"help"},n)))));
  if(l.min_fw)what.push(sec("Requirements"),list([h("li",{},"Firmware "+l.min_fw+" or later")]));
  if(r){
    const use=["Up to "+kb(r.psram_kb)+" of memory"];
    if(r.sd_kb)use.push("Up to "+kb(r.sd_kb)+" on the SD card");
    use.push("Processor use: "+r.cpu);
    what.push(sec("May use"),list(use.map(t=>h("li",{class:"help"},t))));
  }
  what.push(sec("Settings and data"),h("p",{class:"help"},"Settings and saved data are kept."),
    h("p",{class:"help"},"The new version starts after the next restart of the WiCAN."));
  modal({title:added.length?"Install and allow?":"Update "+name+"?",body:h("div",{},...what),
    actions:[{label:"Cancel"},{label:added.length?"Install and allow":"Update",kind:"pri",fn:go}]});
}

/* ask for the install; a refusal that needs a confirmation opens the dialog again with
   the list the device wants now */
async function start(it,added){
  const l=it.latest||{};
  try{
    const r=await post("/install",{id:it.id,version:l.version,confirm_permissions:added});
    toast(r&&r.already?(it.name||it.id)+" "+l.version+" is installed already":"Update of "+(it.name||it.id)+" started","ok");
  }catch(e){
    const d=e.data||{};
    if(e.status===409&&d.code==="needs_confirm_permissions"&&Array.isArray(d.added)){
      dialog(it,d.added,()=>start(it,d.added));return;
    }
    toast("The update was refused: "+(e.message||codeText(d.code)),"err");
  }
  await cx.paint();
}

function updateButton(it,u,c){
  cx=c;
  const j=u.job,l=it.latest;
  if(!(it.available&&it.installable&&l)||(j&&j.active&&j.addon===it.id))return "";   /* its own job shows Cancel instead */
  const busy=!!(j&&j.active)||u.busy_firmware||(u.cellular&&u.cellular.is_cellular);
  return h("button",{class:"btn sm pri",disabled:busy,
    title:u.cellular&&u.cellular.is_cellular?"Downloads need a WiFi connection":
      u.busy_firmware?"A firmware update is running":j&&j.active?"Another update is running":
      "Download "+l.version+" and install it",
    onclick:()=>{const added=it.added_permissions||[];dialog(it,added,()=>start(it,added));}},
    "Update to "+l.version);
}

function note(it,u,c){
  cx=c;
  const j=u.job,l=it.latest,out=[];
  const line=(t,warn)=>out.push(h("div",{class:"help",style:warn?"color:var(--warning)":""},t));
  if(j&&j.active&&j.addon===it.id){
    const pct=j.total?Math.round(100*j.received/j.total):(j.pct||0);
    out.push(h("div",{class:"help"},(JOB[j.state]||j.state)+" "+j.version+
      (j.state==="downloading"?" "+pct+" %":"")+(j.attempt>1?" (attempt "+j.attempt+")":"")+" ",
      j.state==="installing"?"":h("button",{class:"btn sm",onclick:async()=>{
        try{await post("/abort");}catch(e){c.fail(e);}
        await c.paint();}},"Cancel")));
    if(j.state==="downloading")out.push(h("div",{style:"height:6px;max-width:220px;background:var(--surface-3);border-radius:4px;overflow:hidden"},
      h("i",{style:"display:block;height:100%;width:"+pct+"%;background:var(--primary)"})));
    return out;
  }
  if(it.pending)line("Installed "+it.pending+", starts after a restart");
  else if(it.last_result&&it.last_result.state!=="installed")
    line("The update to "+it.last_result.to+(it.last_result.state==="aborted"?" was cancelled":
      " failed: "+codeText(it.last_result.error,it.last_result.detail)),true);
  if(it.installed_yanked)line("This version was withdrawn: "+(it.yank_reason||"no reason given"),true);
  if(it.reason==="needs_firmware"&&l)line("Version "+l.version+" needs firmware "+(it.needs_fw||l.min_fw)+" or later");
  if(it.reason==="unknown_version")line("This version is not in the release list"+(it.available?"; the newest listed one is offered":""));
  if(it.available&&l&&l.summary)line(l.version+": "+l.summary);
  if(it.available&&l&&l.notes_url)out.push(h("div",{},h("a",{href:"#",class:"help",onclick:e=>{e.preventDefault();notes(l.notes_url,l.version);}},"Release notes")));
  return out;
}

/* the line above the table */
function header(u,c){
  cx=c;
  const j=u.job,lc=u.last_check,st=u.list&&u.list.state;
  const link=h("a",{href:"#",onclick:async e=>{e.preventDefault();
    try{await post("/check");toast("Checking the release list","ok");}catch(er){c.fail(er);}
    await c.paint();}},"Check now");
  let t;
  if(j&&j.active&&j.state==="checking")return h("p",{class:"help"},"Add-on updates: checking the release list\u2026");
  if(st==="no_list")t="The release list has no add-ons";
  else if(st==="not_https")t="Add-on updates: the release list address is plain http, and updates need https";
  else if(lc&&!lc.ok)t="Add-on updates: the last check failed ("+codeText(lc.error)+")";
  else if(!lc)t="Add-on updates: not checked yet";
  else t="Add-on updates: checked "+ago(lc.age_s)+(u.updates_available?", "+u.updates_available+(u.updates_available===1?" update":" updates")+" available":"")+
    (u.enabled?"":" (automatic checks are off)");
  return h("p",{class:"help"},t," \u00b7 ",link);
}

/* after an install: the new files start after a restart */
function restartBanner(u,c){
  cx=c;
  const j=u.job;
  if(!(j&&j.state==="installed"&&j.restart_needed)||dismissed.has(j.id))return null;
  return h("div",{style:"margin-bottom:12px"},banner("info","info",
    h("div",{},h("b",{},j.addon+" "+j.version+" is installed."),
      j.restart?" The WiCAN restarts in a moment, so the new version starts.":" It starts after a restart."),
    j.restart?null:h("div",{style:"display:flex;gap:8px;margin-top:6px"},
      h("button",{class:"btn sm pri",onclick:()=>restartNow()},"Restart now"),
      h("button",{class:"btn sm",onclick:()=>{dismissed.add(j.id);cx.paint();}},"Later"))));
}

PAGES.__addonupd={header,note,updateButton,restartBanner,permText,codeText};
})();

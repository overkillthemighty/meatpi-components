/* web_ui_v2: the field kinds of an add-on's settings page (2026-12-28).
   An on-demand chunk, loaded by addons_settings.js (/ui/addons_fields.js) the
   first time a Settings page opens. A classic script: it shares the page's
   global scope (h, ic, chip, sliderCtl, switchCtl, wantsSlider) and sets
   window.ADDON_FIELDS = {kinds, fits, label, check}.
   A kind is (cx, fd, prop) => {el, keys, validate(), showErr(key, msg),
   sync?()}. cx is the page's context (addons_settings.js): cx.vals (the
   values being edited), cx.props (the schema), cx.set(key, v), cx.scripts()
   and cx.autopid() (promises, read once), cx.rows (id -> {first()}) and
   cx.hooks (functions run after every change). validate() paints the
   errors at its own field and returns how many there were.
   The format of fd is the add-on author's ui.json (addon_manager README,
   "The settings page (ui.json)"). Text goes in through h() as text nodes. */
(()=>{
const bytes=s=>new TextEncoder().encode(s).length;
const CTRL=/[\x00-\x1f\x7f]/;
const rx=src=>{
  try{return new RegExp("^(?:"+src+")$");}
  catch(e){console.warn("ui.json: bad regex "+src);return null;}
};
/* the schema's limits for one value: "" when it fits, else a sentence */
const check=(v,p)=>{
  if(!p)return "";
  if(p.type==="string"){
    if(typeof v!=="string")return "Enter some text.";
    if(CTRL.test(v))return "Remove the control characters.";
    if(p.maxLength!=null&&bytes(v)>p.maxLength)
      return "Too long: "+p.maxLength+" bytes at most (now "+bytes(v)+").";
  }else if(p.type==="integer"||p.type==="number"){
    if(typeof v!=="number"||!isFinite(v))return "Enter a number.";
    if(p.type==="integer"&&!Number.isInteger(v))return "Enter a whole number.";
    const lo=p.minimum,hi=p.maximum;
    if((lo!=null&&v<lo)||(hi!=null&&v>hi)){
      if(lo!=null&&hi!=null)return "Enter a number from "+lo+" to "+hi+".";
      return lo!=null?"Enter a number of "+lo+" or more.":"Enter a number of "+hi+" or less.";
    }
  }
  return "";
};
const label=fd=>String(fd.label||fd.key||"").slice(0,60);
/* which setting types a kind can edit */
const FITS={toggle:["boolean"],number:["integer","number"],text:["string"],
  pattern:["string"],words:["string"],scripts:["string"],value:["string"],
  choice:["string","integer"],rows:["string"],ble_device:["string"]};
const fits=(kind,t)=>!!FITS[kind]&&FITS[kind].includes(t);
const errBox=()=>h("div",{class:"help as-err"});
/* one form row: label, control, help, the error line */
const frow=(fd,ctl,err)=>{
  const help=fd.help?String(fd.help).slice(0,400):"";
  const r=h("div",{class:"frow"},h("label",{},label(fd)),h("div",{class:"ctl"},ctl),
    help?h("div",{class:"help"},help):null,err);
  if(fd.key)r.dataset.key=fd.key;
  return r;
};
/* a field with one key: shows its error, and a red edge */
const single=(fd,ctl,run)=>{
  const err=errBox(),el=frow(fd,ctl,err);
  const say=m=>{err.textContent=m;el.classList.toggle("as-bad",!!m);};
  return {el,keys:[fd.key],label:label(fd),showErr:(k,m)=>say(m),
    validate:()=>{const m=run();say(m);return m?1:0;},clear:()=>say("")};
};
const withUnit=(inp,unit)=>unit
  ?h("div",{class:"rowflex"},h("div",{class:"grow"},inp),
    h("span",{class:"help"},String(unit)))
  :inp;
const kinds={};

kinds.toggle=(cx,fd)=>single(fd,
  switchCtl(!!cx.vals[fd.key],v=>cx.set(fd.key,v),{yes:"On",no:"Off"}),()=>"");

kinds.number=(cx,fd,p)=>{
  const k=fd.key;
  if(typeof wantsSlider==="function"&&wantsSlider(k,p)){
    const f=single(fd,sliderCtl({min:p.minimum,max:p.maximum,step:1,
      value:cx.vals[k],unit:fd.unit,onchange:v=>cx.set(k,v)}),()=>"");
    return f;
  }
  const inp=h("input",{type:"number",value:cx.vals[k]??"",min:p.minimum,max:p.maximum,
    placeholder:fd.placeholder,oninput:e=>{
      const t=e.target.value;
      cx.set(k,t===""?"":(isFinite(Number(t))?Number(t):t));}});
  return single(fd,withUnit(inp,fd.unit),()=>check(cx.vals[k],p));
};

kinds.text=(cx,fd,p)=>{
  const k=fd.key;
  const inp=h("input",{type:"text",value:cx.vals[k]??"",placeholder:fd.placeholder,
    autocomplete:"off",spellcheck:"false",oninput:e=>cx.set(k,e.target.value)});
  return single(fd,inp,()=>check(cx.vals[k],p));
};

kinds.pattern=(cx,fd,p)=>{
  const k=fd.key,re=fd.regex?rx(fd.regex):null;
  const inp=h("input",{type:"text",value:cx.vals[k]??"",placeholder:fd.placeholder,
    autocomplete:"off",spellcheck:"false",oninput:e=>cx.set(k,e.target.value)});
  return single(fd,inp,()=>{
    const v=cx.vals[k],m=check(v,p);
    if(m)return m;
    if(v!==""&&re&&!re.test(v))
      return "That is not valid."+(fd.example?" Write it like "+fd.example+".":"");
    return "";
  });
};

kinds.choice=(cx,fd,p)=>{
  const k=fd.key,isInt=p.type==="integer";
  const sel=h("select",{onchange:e=>
    cx.set(k,isInt?Number(e.target.value):e.target.value)});
  const options=()=>{
    if(fd.choices_from){
      const src=cx.rows[fd.choices_from];
      return (src?src.first():[]).map(v=>({value:v,label:v}));
    }
    return (fd.choices||[]).filter(c=>c&&c.value!=null)
      .map(c=>({value:c.value,label:String(c.label==null?c.value:c.label)}));
  };
  const paint=()=>{
    const cur=cx.vals[k],list=options();
    const all=[];
    if(fd.empty_label!=null&&!isInt)all.push({value:"",label:String(fd.empty_label)});
    all.push(...list);
    if(!all.some(c=>String(c.value)===String(cur)))
      all.push({value:cur,label:cur+" (not in the list)"});
    sel.replaceChildren(...all.map(c=>h("option",{value:c.value,
      selected:String(c.value)===String(cur)},c.label)));
  };
  paint();
  /* a name taken out of the rows can no longer be picked: say so at Save */
  const f=single(fd,sel,()=>{
    const cur=cx.vals[k];
    if(!fd.choices_from||cur===""||options().some(c=>String(c.value)===String(cur)))
      return "";
    return cur+" is no longer in the list: pick another"+
      (fd.empty_label!=null?" or "+fd.empty_label:"")+".";
  });
  f.sync=paint;
  return f;
};

/* a comma list shown as chips: words, and scripts (o.suggest lists more).
   exclusive_with (2026-12-30): keys of other lists; an entry may be in only
   one of them (not offered, not added, an error when stored in both) */
const listField=(cx,fd,p,o)=>{
  const k=fd.key,re=fd.pattern?rx(fd.pattern):(o.pattern||null);
  const split=v=>String(v??"").split(",").map(s=>s.trim()).filter(Boolean);
  const get=()=>split(cx.vals[k]);
  const norm=w=>fd.upper?w.trim().toUpperCase():w.trim();
  const ex=[].concat(fd.exclusive_with||[]).map(String).filter(x=>x!==k&&cx.props[x]);
  /* the label of the other list that holds w, or "" */
  const taken=w=>{
    for(const k2 of ex)if(split(cx.vals[k2]).map(norm).includes(w)){
      const f2=cx.fields.find(x=>x.keys.includes(k2));
      return f2?f2.label:k2;
    }
    return "";
  };
  const box=h("div",{class:"as-chips"}),sug=h("div",{class:"as-sug"});
  const inp=h("input",{type:"text",placeholder:fd.placeholder||o.hint,
    autocomplete:"off",spellcheck:"false"});
  const note=h("div",{class:"help as-err"});
  const bad=w=>"\""+w+"\" is not valid."+(fd.example?" Write it like "+fd.example+".":"");
  const put=a=>{cx.set(k,a.join(","));draw();};
  const add=raw=>{
    const cur=get();
    for(const w of String(raw).split(",").map(norm).filter(Boolean)){
      if(re&&!re.test(w)){note.textContent=bad(w);return;}
      const t=taken(w);
      if(t){note.textContent="\""+w+"\" is already under \""+t+"\". Remove it there first.";return;}
      if(!cur.includes(w))cur.push(w);
    }
    note.textContent="";inp.value="";put(cur);
  };
  inp.addEventListener("keydown",e=>{
    if(e.key==="Enter"||e.key===","){e.preventDefault();add(inp.value);}});
  inp.addEventListener("blur",()=>{if(inp.value.trim())add(inp.value);});
  function draw(){
    const cur=get();
    box.replaceChildren(...cur.map(w=>{
      const t=taken(w),n=t?"also under "+t:(o.note?o.note(w):"");
      return h("span",{class:"chip "+(n?"warn":"info"),title:n},h("span",{class:"d"}),
        w+(n?" ("+n+")":""),
        h("button",{type:"button",class:"as-x",title:"Remove "+w,
          "aria-label":"Remove "+w,onclick:()=>put(cur.filter(x=>x!==w))},"\u00d7"));
    }));
    sug.replaceChildren(...(o.suggest?o.suggest(cur,w=>put([...get(),w]),taken):[]));
  }
  draw();
  if(o.ready)o.ready.then(draw);
  const f=single(fd,h("div",{},box,sug,inp,note),()=>{
    const cur=get();
    for(const w of cur)if(re&&!re.test(w))return bad(w);
    for(const w of cur){
      const t=taken(w);
      if(t)return "\""+w+"\" is also under \""+t+"\". Keep it in one list only.";
    }
    return check(cx.vals[k],p);
  });
  if(ex.length){
    /* the other list changed: redraw, and drop an error that no longer holds */
    f.sync=()=>{draw();if(!get().some(taken))f.clear();};
    queueMicrotask(draw);             /* once every field exists: its label */
  }
  return f;
};

kinds.words=(cx,fd,p)=>listField(cx,fd,p,{hint:"Type a word and press Enter"});

/* the scripts of GET /api/scripts that start with the prefix, as words */
kinds.scripts=(cx,fd,p)=>{
  const pre=String(fd.prefix||"");
  let names=null;
  const ready=cx.scripts().then(a=>{
    names=a.filter(n=>n.startsWith(pre)&&n.endsWith(".be"))
      .map(n=>n.slice(pre.length,-3)).filter(Boolean).sort();
  });
  return listField(cx,fd,p,{hint:"Or type a script name and press Enter",
    pattern:/^[A-Za-z0-9_]+$/,ready,
    note:w=>(names&&!names.includes(w))?"no script on the unit":"",
    suggest:(cur,pick,taken)=>{
      if(names==null)return [];
      const free=names.filter(n=>!cur.includes(n)&&!taken(n));
      if(!names.length)return [h("span",{class:"help"},
        "No script"+(pre?" starting with "+pre:"")+
        " is on the unit yet. Add one on the Scripts page.")];
      return [h("span",{class:"help"},free.length?"Add a script:":"No other script to add."),
        ...free.map(n=>h("button",{type:"button",class:"btn sm gh",
          onclick:()=>pick(n)},ic("plus"),n))];
    }});
};

/* one car value: a pick from GET /api/autopid, or typed */
kinds.value=(cx,fd,p)=>{
  const k=fd.key,OTHER="\u0001other";
  let list=[];
  const sel=h("select",{onchange:e=>{
    if(e.target.value===OTHER){txt.style.display="";txt.focus();return;}
    txt.style.display="none";cx.set(k,e.target.value);txt.value=e.target.value;}});
  const txt=h("input",{type:"text",placeholder:fd.placeholder||"Name of the value",
    autocomplete:"off",spellcheck:"false",oninput:e=>cx.set(k,e.target.value)});
  const paint=()=>{
    const cur=String(cx.vals[k]??""),known=list.some(v=>v.name===cur);
    const opts=[h("option",{value:"",selected:cur===""},"(none)"),
      ...list.map(v=>h("option",{value:v.name,selected:v.name===cur},
        v.name+(v.unit?" ("+v.unit+")":""))),
      h("option",{value:OTHER,selected:cur!==""&&!known},"Other: type the name")];
    sel.replaceChildren(...opts);
    txt.value=cur;
    txt.style.display=(cur!==""&&!known)?"":"none";
    sel.style.display=list.length?"":"none";
    if(!list.length)txt.style.display="";
  };
  paint();
  cx.autopid().then(a=>{list=a;paint();});
  return single(fd,h("div",{style:"display:flex;flex-direction:column;gap:6px"},sel,txt),
    ()=>check(cx.vals[k],p));
};

/* a Bluetooth device from the unit's own search (2026-12-31): a text box and
   Find device. POST /api/addons/<id>/find starts the search, GET shows it every
   second, DELETE ends it (addon_manager README, HTTP API). The text box takes the
   address by hand too, checked as the server checks it. */
const BLE_ADDR=/^[0-9a-fA-F]{2}(:[0-9a-fA-F]{2}){5}( (random|public))?$/;
const BLE_ERR="must be a Bluetooth address like aa:bb:cc:dd:ee:ff, optionally followed by random";
const BLE_NONE="No device found. Make sure it is on and nearby (some devices advertise "+
  "only after a button press), then try again.";
kinds.ble_device=(cx,fd,p)=>{
  const k=fd.key,url="/api/addons/"+encodeURIComponent(cx.id)+"/find";
  let on=false,tm=0,busy=false;
  const inp=h("input",{type:"text",value:cx.vals[k]??"",placeholder:fd.placeholder||
    "aa:bb:cc:dd:ee:ff",autocomplete:"off",spellcheck:"false",
    oninput:e=>cx.set(k,e.target.value)});
  const findBtn=h("button",{type:"button",class:"btn sm"},"Find device");
  const stopBtn=h("button",{type:"button",class:"btn sm",style:"display:none"},"Stop");
  const state=h("div",{class:"help"}),list=h("div",{}),note=h("div",{class:"help"});
  const end=()=>{
    on=false;clearInterval(tm);
    stopBtn.style.display="none";findBtn.disabled=false;
  };
  const del=()=>api(url,{method:"DELETE"}).catch(()=>{});
  const say=m=>{state.textContent=m;};
  const pick=d=>{
    const v=d.addr+(d.random?" random":"");
    inp.value=v;cx.set(k,v);
    end();del();say("");list.replaceChildren();note.textContent="";
  };
  const draw=ds=>{
    list.replaceChildren(...ds.map(d=>h("button",{type:"button",class:"btn sm gh as-pick",
      onclick:()=>pick(d)},h("b",{},d.name||"No name"),
      h("span",{},d.rssi+" dBm"),h("span",{class:"help"},d.addr))));
    note.textContent=ds.length?"Only devices that match this add-on are listed.":"";
  };
  const poll=async()=>{
    if(!on||busy)return;
    busy=true;
    try{
      const d=await api(url);
      if(!on)return;
      /* the unit runs one search: another field of this add-on took it (not
         ours to end, and its devices are not ours to pick) */
      if(d.key&&d.key!==k){end();draw([]);say("Another field started a search.");return;}
      const ds=Array.isArray(d.devices)?d.devices:[];
      draw(ds);
      if(d.scanning){say("Looking for devices, "+Math.max(0,d.left_s|0)+" s left");return;}
      end();
      say(d.error?String(d.error):(ds.length?"The search is over. Tap a device.":BLE_NONE));
    }catch(e){end();say(e.message||"The search failed.");}
    finally{busy=false;}
  };
  findBtn.onclick=async()=>{
    findBtn.disabled=true;say("");draw([]);
    try{
      await api(url,{method:"POST",body:{key:k}});
    }catch(e){findBtn.disabled=false;say(e.message||"The search did not start.");return;}
    on=true;stopBtn.style.display="";
    say("Looking for devices");
    tm=setInterval(poll,1000);poll();
  };
  stopBtn.onclick=async()=>{
    end();say("");
    await del();
  };
  /* leaving the page: the unit ends it after 10 s anyway */
  cx.onStop.push(()=>{if(on){end();del();}else clearInterval(tm);});
  return single(fd,h("div",{},h("div",{class:"rowflex"},h("div",{class:"grow"},inp),
    findBtn,stopBtn),state,list,note),()=>{
    const v=cx.vals[k];
    if(typeof v!=="string")return "Enter some text.";
    return (v===""||BLE_ADDR.test(v))?"":BLE_ERR;
  });
};

/* ---- rows: numbered keys edited as one table ---- */
const B64=/^[A-Za-z0-9+/]{43}$/;
/* 64 hex digits, or 32 bytes in base64 (padding optional): lower-case hex, or "" */
const pubkey=s=>{
  const t=s.trim();
  if(/^[0-9a-fA-F]{64}$/.test(t))return t.toLowerCase();
  const b=t.replace(/=+$/,"").replace(/-/g,"+").replace(/_/g,"/");
  if(!B64.test(b))return "";
  try{
    return [...atob(b+"=")].map(c=>c.charCodeAt(0).toString(16).padStart(2,"0")).join("");
  }catch(e){return "";}
};
const PUBKEY_ERR="A public key is 64 hex digits, or the 44 characters of base64 "+
  "that the Meshtastic app shows.";
/* the text of a key split on spaces into n columns; the last takes the rest */
const split=(t,n)=>{
  const o=[];let s=t.trim();
  for(let i=0;i<n-1;i++){
    const m=s.match(/^(\S+)\s*([\s\S]*)$/);
    if(!m){o.push("");continue;}
    o.push(m[1]);s=m[2];
  }
  o.push(s);
  return o;
};

kinds.rows=(cx,fd)=>{
  const keys=fd.keys,cols=fd.columns,n=cols.length;
  const res=cols.map(c=>c.pattern?rx(c.pattern):null);
  const cells=keys.map(k=>split(String(cx.vals[k]??""),n));
  const opened=new Set(),inputs=keys.map(()=>[]),errRows=keys.map(()=>null);
  const msgs=keys.map(()=>"");
  const join=i=>cells[i].map(s=>s.trim()).filter(Boolean).join(" ");
  const shown=i=>opened.has(i)||join(i)!=="";
  const store=i=>cx.set(keys[i],join(i));
  const body=h("div",{class:"scroll"}),tbl=h("div",{});
  const addBtn=h("button",{type:"button",class:"btn sm",style:"margin-top:8px",
    onclick:()=>{
      const i=keys.findIndex((_,j)=>!shown(j));
      if(i<0)return;
      opened.add(i);draw();
      if(inputs[i][0])inputs[i][0].focus();}},ic("plus"),"Add");
  const conv=(i,j)=>{
    if(cols[j].convert!=="pubkey")return;
    const v=pubkey(cells[i][j]);
    if(v&&v!==cells[i][j]){
      cells[i][j]=v;store(i);
      if(inputs[i][j])inputs[i][j].value=v;
    }
  };
  const say=(i,m)=>{
    msgs[i]=m;
    if(errRows[i]){
      errRows[i].firstChild.firstChild.textContent=m;
      errRows[i].style.display=m?"":"none";
    }
  };
  function draw(){
    const rows=[];
    keys.forEach((k,i)=>{
      if(!shown(i)){inputs[i]=[];errRows[i]=null;return;}
      inputs[i]=cols.map((c,j)=>h("input",{type:"text",value:cells[i][j],
        placeholder:c.placeholder,autocomplete:"off",spellcheck:"false",
        "aria-label":c.label||c.name,oninput:e=>{
          cells[i][j]=e.target.value;store(i);say(i,"");},
        onchange:()=>conv(i,j)}));
      rows.push(h("tr",{},...inputs[i].map(x=>h("td",{},x)),
        h("td",{},h("button",{type:"button",class:"btn sm gh danger",title:"Remove this row",
          onclick:()=>{cells[i]=cells[i].map(()=>"");opened.delete(i);store(i);
            draw();}},ic("trash")))));
      errRows[i]=h("tr",{style:msgs[i]?"":"display:none"},
        h("td",{colspan:n+1,style:"padding-top:0"},h("div",{class:"help as-err"},msgs[i])));
      rows.push(errRows[i]);
    });
    tbl.replaceChildren(rows.length?h("table",{class:"tbl as-rows"},
      h("thead",{},h("tr",{},...cols.map(c=>h("th",{},c.label||c.name)),h("th",{},""))),
      h("tbody",{},...rows)):null);
    addBtn.style.display=keys.some((_,i)=>!shown(i))?"":"none";
    cx.change();
  }
  body.append(tbl);
  const el=frow(fd,h("div",{},body,addBtn),null);
  draw();
  if(fd.id)cx.rows[fd.id]={first:()=>keys.map((_,i)=>cells[i][0].trim()).filter(Boolean)};
  const validate=()=>{
    let bad=0;
    keys.forEach((k,i)=>{
      if(!shown(i)){return;}
      let m="";
      if(join(i)!==""){
        cols.forEach((c,j)=>{
          if(m)return;
          conv(i,j);
          const v=cells[i][j].trim(),lb=c.label||c.name;
          if(!v){if(!c.optional)m="Fill in "+lb+".";return;}
          if(j<n-1&&/\s/.test(v)){m=lb+" cannot contain spaces.";return;}
          if(c.convert==="pubkey"){if(!pubkey(v))m=PUBKEY_ERR;return;}
          if(res[j]&&!res[j].test(v))
            m=lb+" is not valid."+(c.example?" Write it like "+c.example+".":"");
        });
      }
      if(!m)m=check(join(i),cx.props[k]);
      say(i,m);
      if(m)bad++;
    });
    return bad;
  };
  const showErr=(k,m)=>{
    const i=keys.indexOf(k);
    opened.add(i);draw();say(i,m);
  };
  return {el,keys,label:label(fd),validate,showErr};
};

window.ADDON_FIELDS={kinds,fits,label,check};
})();

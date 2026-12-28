const {chromium}=require('playwright');const fs=require('fs');
(async()=>{const b=await chromium.launch();const pg=await b.newPage();
 const errs=[];pg.on('pageerror',e=>errs.push(e.message));
 await pg.goto('file://'+process.argv[2]);await pg.waitForTimeout(500);
 // an "everything" graph: each chain ends in its own channel (8 channels max, so several graphs)
 const N=(id,type,p)=>({id,type,x:0,y:0,p:p||{}});
 const graphs={};
 for(const n of ['ik','scrub','wave','breath'])graphs[n]=await pg.evaluate(n=>window.__animPreset(n),n);
 graphs.all1={format:'anim-mapping',version:1,nodes:[
  N('k1','in.knob',{value:.3,bind:'cc 1'}),N('k2','in.knob',{value:.6,bind:'cc 2'}),N('lf','in.lfo',{hz:.7,shape:'triangle',depth:.8}),N('lq','in.lfo',{hz:1.3,shape:'square',depth:1}),N('ls','in.lfo',{hz:.53,shape:'saw',depth:.5}),N('cn','in.const',{value:.25}),
  N('sc','fx.scale',{gain:-1.4,offset:.9,clamp:'on'}),N('cu','fx.curve',{shape:'s-curve',amount:.8}),N('c2','fx.curve',{shape:'ease-in',amount:1}),N('c3','fx.curve',{shape:'ease-out',amount:1}),N('c4','fx.curve',{shape:'ease-in-out',amount:1}),
  N('o1','out.ch',{ch:1}),N('o2','out.ch',{ch:2,min:500,max:3500}),N('o3','out.ch',{ch:3}),N('o4','out.ch',{ch:4}),N('o5','out.ch',{ch:5}),N('o6','out.ch',{ch:6}),N('o7','out.ch',{ch:7}),N('o8','out.ch',{ch:8}),
  N('su','fx.sum',{ga:.7,gb:-.4,offset:.3})],
  wires:[['k1.out','sc.in'],['sc.out','o1.in'],['k2.out','cu.in'],['cu.out','o2.in'],['lf.out','c2.in'],['c2.out','su.a'],['lq.out','su.b'],['su.out','o3.in'],['ls.out','c3.in'],['c3.out','o4.in'],['cn.out','c4.in'],['c4.out','o5.in'],['k2.out','o6.in']]};
 graphs.all2={format:'anim-mapping',version:1,nodes:[
  N('k1','in.knob',{value:.3}),N('k2','in.knob',{value:.6}),N('sl','fx.slew',{rate:1.1}),N('lp','fx.lowpass',{tau:200}),N('fo','fx.follow',{freq:1.7,zeta:.2}),N('an','fx.anticipate',{lead:130,amount:.5}),N('de','fx.delay',{ms:330}),
  N('fa','map.fan',{ga:.9,oa:.05,gb:-.5,ob:.8,gc:.3,oc:.1}),N('s1','map.scrub',{take:'wave'}),N('s2','map.scrub',{take:'nod'}),N('i1','kin.ik2',{l1:1,l2:.7,elbow:'up'}),N('i2','kin.ik2',{l1:1,l2:1,elbow:'down'}),
  N('o1','out.ch',{ch:1}),N('o2','out.ch',{ch:2}),N('o3','out.ch',{ch:3}),N('o4','out.ch',{ch:4}),N('o5','out.ch',{ch:5}),N('o6','out.ch',{ch:6}),N('o7','out.ch',{ch:7}),N('o8','out.ch',{ch:8}),
  N('br','in.breath',{rate:20,depth:.8,ratio:.3,irregular:.5}),N('wa','in.wander',{period:1.5,depth:.9})],
  wires:[['k1.out','sl.in'],['sl.out','o1.in'],['k1.out','lp.in'],['lp.out','fo.in'],['fo.out','o2.in'],['k2.out','an.in'],['an.out','de.in'],['de.out','o3.in'],['k1.out','fa.in'],['fa.a','o4.in'],['k2.out','s1.pos'],['s1.b','o5.in'],['k1.out','s2.pos'],['s2.b','o6.in'],['k1.out','i1.x'],['k2.out','i1.y'],['i1.shoulder','o7.in'],['br.out','o8.in']]};
 graphs.all3={format:'anim-mapping',version:1,nodes:[
  N('k1','in.knob',{value:.3}),N('k2','in.knob',{value:.6}),N('i2','kin.ik2',{l1:1,l2:1,elbow:'down'}),N('wa','in.wander',{period:1.5,depth:.9}),N('o1','out.ch',{ch:1}),N('o2','out.ch',{ch:2}),N('o3','out.ch',{ch:3}),N('s3','map.scrub',{take:'reach and grab'}),N('o4','out.ch',{ch:4}),N('o5','out.ch',{ch:5})],
  wires:[['k1.out','i2.x'],['k2.out','i2.y'],['i2.elbow','o1.in'],['wa.out','o2.in'],['i2.shoulder','o3.in'],['k1.out','s3.pos'],['s3.a','o4.in'],['s3.c','o5.in']]};
 graphs.wide={format:'anim-mapping',version:1,nodes:[
  N('k1','in.knob',{value:.3}),N('k2','in.knob',{value:.6}),N('lf','in.lfo',{hz:.53,shape:'triangle',depth:.8}),N('br','in.breath',{rate:16,depth:.7,ratio:.4,irregular:.3}),
  N('sc','fx.scale',{gain:-1.2,offset:.8,clamp:'on'}),N('lp','fx.lowpass',{tau:150}),N('fa','map.fan',{ga:.9,oa:.05,gb:-.5,ob:.8,gc:.3,oc:.1}),
  N('o9','out.ch',{ch:9}),N('o10','out.ch',{ch:10,min:500,max:3500}),N('o11','out.ch',{ch:11}),N('o12','out.ch',{ch:12}),N('o13','out.ch',{ch:13}),N('o14','out.ch',{ch:14}),N('o15','out.ch',{ch:15}),N('o16','out.ch',{ch:16})],
  wires:[['k1.out','sc.in'],['sc.out','o9.in'],['k2.out','lp.in'],['lp.out','o10.in'],['lf.out','o11.in'],['br.out','o12.in'],['k1.out','fa.in'],['fa.a','o13.in'],['fa.b','o14.in'],['fa.c','o15.in'],['lp.out','o16.in']]};
 graphs.hold={format:'anim-mapping',version:1,nodes:[
  N('k1','in.knob',{value:.3}),N('k2','in.knob',{value:.6}),N('h1','fx.hold',{start:.2,fade:.3}),N('h2','fx.hold',{fade:.02}),N('h3','fx.hold',{}),N('o1','out.ch',{ch:1}),N('o2','out.ch',{ch:2}),N('o3','out.ch',{ch:3})],
  wires:[['k1.out','h1.in'],['k2.out','h1.on'],['h1.out','o1.in'],['k2.out','h2.in'],['k1.out','h2.on'],['h2.out','o2.in'],['k1.out','h3.in'],['h3.out','o3.in']]};
 let lcg=12345;const rnd=()=>{lcg=(Math.imul(lcg,1103515245)+12345)>>>0;return (lcg>>>8)/16777216;};
 for(const [name,g] of Object.entries(graphs)){
   const ins=g.nodes.filter(n=>n.type==='in.knob'||n.type==='in.chan').map(n=>n.id);const sched=[];
   ins.forEach(id=>{sched.push({f:0,id,v:+rnd().toFixed(3)});for(let f=25;f<600;f+=25+Math.floor(rnd()*40))sched.push({f,id,v:+rnd().toFixed(3)});});
   const res=await pg.evaluate(([g,sched])=>window.__animTest(g,600,sched),[g,sched]);
   fs.writeFileSync('par/'+name+'.json',JSON.stringify(g));
   fs.writeFileSync('par/'+name+'.sched',sched.map(e=>`${e.f} ${e.id} ${e.v}`).join('\n')+'\n');
   fs.writeFileSync('par/'+name+'.editor',res.map(r=>r.map(v=>v===null?'-':v.toFixed(6)).join(' ')).join('\n')+'\n');
 }
 console.log('errs',JSON.stringify(errs),Object.keys(graphs).join(','));await b.close();})();

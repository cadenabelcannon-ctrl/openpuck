// Run from the repository root with node tests/link4_panel.js.
const assert = require('node:assert/strict');
const html = require('node:fs').readFileSync('docs/index.html','utf8');
const source = html.split('<script>')[1].split('</script>')[0];
new Function(source);
const fields = {}, $ = key => fields[key] ||= {
  style: {}, dataset:{}, classList: { toggle() {},add() {} }, setAttribute() {}
};
let stats = new Uint8Array(253), trace, extra, tl;
stats[0]=1;
stats[2]=96;
stats[9]=19;
stats[233]=78;
stats[252]=231;
const modes=source.match(/const MODE_NAMES = .*;/)[0];
const controller = new Function('$','readFrame','send','updateSwitchImport','archivePacket',modes+
  'let lastP=null,lsData,lsSlot=0,dev={},copied; const xchg=f=>f(),toast=()=>{},navigator={clipboard:{writeText:x=>copied=x}};'+source.match(/const u16=.*;/)[0]+
  source.slice(source.indexOf('function parseStats('),source.indexOf('$("#lsCopySession").onclick'))+
  'let l5Writing=false;'+source.slice(source.indexOf('function showChannel('),source.indexOf('$("#crcChoice").onchange'))+
  source.slice(source.indexOf('function recoverySummary('),source.indexOf('function reportView('))+
  'return async()=>{const d=lsData=await readLinkStats();showLinkDetails(d,d.slots[0]); showChannel(d);'+
  'copied=""; await $("#copyLiveRun").onclick();return Object.assign({},d.saved,{raw:storedText(),live:copied});}');
$('#age7').selectedOptions=[{textContent:'Latest'}];
let state,liveRecord;
const read=controller($,async marker=>marker===0xB5?stats:marker===0xB7?extra:marker===0xB8?tl:trace,async()=>{},()=>{},async(id,i)=>id===6?state:liveRecord.slice(i*208,i*208+208));
(async()=>{
  for(const [v,len,id] of [[2,88,1],[3,104,2],[4,136,3],[5,136,3],[6,232,4]]){
    stats[230]=v;
    trace=new Uint8Array(len);
    trace[0]=id;
    if(id>=3) trace[104]=200;
    if(id===4){
      trace[136]=201;trace[140]=1;trace[148]=3;trace[152]=2;trace[156]=4;
      trace[160]=200;trace[164]=250;trace[165]=2;
      trace[174]=80;trace[175]=200;trace[179]=199;
    }
    const saved=await read();
    assert(!saved.trace.includes('unavailable'));
    if(id>=3) assert.equal(saved.cycles[3],200);
    if(id===4){
      assert.match(saved.trace,/Ch 80 · 199 fresh \/ 200 active D polls \(99.50%\)/);
      assert.equal($('#l4Episodes').textContent,4);
      assert.equal($('#l4Mean').textContent,'−76.2 dBm');
      assert.equal($('#l4Retry').textContent,'66.7%');
      assert.match($('#lsActual').textContent,/D 100%/);
    }
  }
  trace=trace.slice(0,231);
  assert.match((await read()).trace,/unavailable/);
  stats[2]=249;stats[230]=7;
  trace=new Uint8Array(232);trace[0]=4;trace[104]=200;
  extra=new Uint8Array(216);extra.set([1,63,80,0,8]);
  extra.set(extra.slice(0,108),108);
  const current=await read();
  assert.match(current.trace,/Cabinet Auto/);
  assert.equal(current.link5.sweeps,8);
  extra=extra.slice(0,215);
  assert.match((await read()).trace,/Link5 detail unavailable/);
  stats[230]=8;
  extra=new Uint8Array(228);extra[216]=6;
  extra.set([1,63,80,0,8]);extra.set(extra.slice(0,108),108);
  tl=new Uint8Array(240);tl.set([1,1,42,3,1,1]);
  tl.set([2,22,10,0,0,0,5,0,9,0,13,0,107,0,111,0,123,0,30,0,1,0,80,1],45);
  const l6=await read();
  assert.match(l6.trace,/Emergency A activated/);
  assert.match(l6.trace,/corrupt 9 · valid 13 · fresh 107 · USB 111 · stable 123/);
  tl[46]=250;
  assert.match((await read()).trace,/timeline unavailable/);
  // A successful prior save must not mask a failed current attempt.
  const status=new Function(modes+source.slice(source.indexOf('function sharedRadio('),source.indexOf('const engineNames='))+
   source.slice(source.indexOf("function saveDescription("),source.indexOf("function showLinkDetails("))+"return saveDescription;")();
  const message=(state,volume=0,mode=4)=>status({save:{state,mode,volume}});
  assert.match(message(0),/No shutdown/);
  assert.match(message(1),/pending/);
  assert.match(message(2),/Retrying/);
  assert.match(message(3),/failed/);
  assert.match(message(4),/verified this boot/);
  assert.match(message(5),/Older history/);
  assert.match(message(4,2),/read-only/);
  assert.match(message(4,0,0),/require Switch Pro/);
  assert.match(status({}),/cannot confirm/);
  // Current device is in Steam. Each stored record must retain the saved USB
  // mode even after a reboot into Steam to make the panel available again.
  extra=new Uint8Array(242);
  extra.set([1,63,80,0,8]);extra.set(extra.slice(0,108),108);extra[216]=7;
  state=new Uint8Array(208);
  state.set([1,4,0]);state.set(stats.slice(230,252),3);
  state.set([1,0,74,1,2],27);
  stats[9]=17; // one saved controller, now off
  tl[46]=22;
  trace[6]=1;trace[2]=12;
  stats[28]=85; // live connection time in seconds
  liveRecord=new Uint8Array(624);
  liveRecord.set(stats.slice(230,252));
  liveRecord.set(trace,22);
  liveRecord.set(extra.slice(108,216),254);
  liveRecord.set(tl,362);
  liveRecord[4]=82;liveRecord[29]=0xa0; // 82s Steam session
  const names=new Function(modes+'return MODE_NAMES;')();
  assert.equal(names.length,13);
  assert.match(names[5],/DualSense \(PC\)/);
  assert.match(names[7],/PC, clean/);
  for(let m=0;m<13;m++){
    state[32]=1; trace[7]=0xa0|m;
    const saved=await read();
    assert.ok(saved.raw.includes('USB mode · '+names[m]+' · '),m);
    assert.match(saved.live,/USB mode · Steam \(puck\) · Controller 1 · 82 s/);
    const stream=![0,1,3,10].includes(m);
    assert.equal(saved.usbMax,stream?12:null);
    assert.equal(saved.trace.includes('USB 111'),stream);
    assert.equal(saved.trace.includes('longest interval 12 ms'),stream);
    assert.match($('#saveResult').textContent,/verified this boot/);
    assert.match($('#radioScope').textContent,/Steam \(puck\).*All USB modes/);
    assert.doesNotMatch($('#lsSetup').innerHTML,/Select Switch Pro/);
    assert.equal($('#channelChoice').disabled,false);
    assert.equal($('#crcChoice').disabled,false);
    assert.equal($('#pollScope').textContent,'Controller polling');
    assert.match($('#channelStatus').textContent,/Replug/);
    assert.equal(status({save:{mode:m,shared:true,state:4}}),'Saved and verified this boot.');
  }
  for(let m=0;m<13;m++){
    state[2]=m;
    liveRecord[29]=0xa0|m;
    const {live}=await read();
    assert.ok(live.includes('USB mode · '+names[m]+' · Controller 1 · 82 s'));
    assert.doesNotMatch(live,/Live counters only/);
  }
  // If the live snapshot has the wrong source, discard its trace and use
  // only the matching counter data. Do the same with old Steam firmware.
  state[2]=0;
  assert.match((await read()).live,/85 s connected[\s\S]*Live counters only/);
  // Legacy devices remain restricted regardless of the panel version.
  state[32]=0;trace[7]=0;
  assert.match((await read()).raw,/USB mode · Switch Pro \+ gyro/);
  assert.match((await read()).live,/85 s connected[\s\S]*Live counters only/);
  assert.equal($('#channelChoice').disabled,true);
  assert.equal($('#crcChoice').disabled,true);
  assert.equal($('#pollScope').textContent,'Switch Pro polling');
  assert.match($('#radioScope').textContent,/Switch Pro \+ gyro only/);
  assert.match($('#saveResult').textContent,/require Switch Pro/);
  state[2]=4;
  await read();
  assert.equal($('#crcChoice').disabled,false);
  assert.equal($('#channelChoice').disabled,false);
  console.log('Panel session versions 2–8, incomplete frames and all 13 USB modes passed');
})().catch(e=>{console.error(e);process.exitCode=1;});

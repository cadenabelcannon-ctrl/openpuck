// Run from the repository root with node tests/link4_panel.js.
const assert = require('node:assert/strict');
const html = require('node:fs').readFileSync('docs/index.html','utf8');
const source = html.split('<script>')[1].split('</script>')[0];
new Function(source);
const fields = {}, $ = key => fields[key] ||= {
  style: {}, classList: { toggle() {} }, setAttribute() {}
};
let stats = new Uint8Array(253), trace, extra, tl;
stats[0]=1;
stats[2]=96;
stats[9]=19;
stats[233]=78;
stats[252]=231;
const controller = new Function('$','readFrame','send','updateSwitchImport',
  'let lastP=null;'+source.match(/const u16=.*;/)[0]+
  source.slice(source.indexOf('function parseStats('),source.indexOf('$("#lsCopySession").onclick'))+
  'return async()=>{const d=await readLinkStats();showLinkDetails(d,d.slots[0]);return d.saved;}');
const read=controller($,async marker=>marker===0xB5?stats:marker===0xB7?extra:marker===0xB8?tl:trace,async()=>{},()=>{});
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
  const status=new Function(source.slice(source.indexOf("function saveDescription("),source.indexOf("function showLinkDetails("))+"return saveDescription;")();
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
  console.log('Panel session versions 2–8 and incomplete frames passed');
})().catch(e=>{console.error(e);process.exitCode=1;});

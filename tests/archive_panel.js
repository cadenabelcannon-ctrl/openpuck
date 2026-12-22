const assert=require('node:assert/strict');
const html=require('node:fs').readFileSync('docs/index.html','utf8');
const src=html.split('<script>')[1].split('</script>')[0];
const slice=(a,b)=>src.slice(src.indexOf(a),src.indexOf(b,src.indexOf(a)));
const code=src.match(/const u16=.*;/)[0]+slice('function crc32(', 'const u32le=')+
  slice('async function archivePacket(', 'function buildBackup(')+
  slice('function parseStats(', 'function gapText(');
assert.match(html,/Panel 0\.17\.0/);
new Function(src); // Parse the entire inline application too.
function report(info,trace){
 const fields={'#age7':{selectedOptions:[{textContent:'Latest'}]},
   '#lsSavedInfo':{textContent:info},'#lsTrace':{textContent:trace}};
 const nodes=[];
 const element=()=>({style:{},append(child){nodes.push(child)},replaceChildren(){nodes.length=0}});
 const view=new Function('$','document',slice('function recoverySummary(', 'function render121(')+
   ';return {storedText,reportView}')(
   k=>fields[k]||{textContent:''},{createElement:element});
 const text=view.storedText();
 view.reportView(element(),text);
 return {text,visible:nodes.map(n=>n.textContent).filter(Boolean).join('\n')};
}
const writes=[];
let ack;
const api=new Function('send','readFrame',code+'; return {crc32,readLinkStats,restoreRadio,validateRadio,runMode}')(
 async bytes=>{writes.push(bytes);ack=new Uint8Array(210);ack.set([bytes[1],bytes[2],1]);},
 async m=>{assert.equal(m,0xb9);return ack;});
(async()=>{
 const b=new Uint8Array(208);b.set([1,80,2,0,63,3,1]);
 new DataView(b.buffer).setUint32(204,api.crc32(b.slice(0,204)),true);
 await api.restoreRadio([...b]);
 assert.equal(writes.length,4);
 assert.deepEqual(writes.flatMap(x=>x.slice(3)),[...b]);
 b[100]^=1;
 await assert.rejects(()=>api.restoreRadio([...b]),/checksum/);
 assert.equal(writes.length,4);
 const saved=new Uint8Array(602);
 saved.set([8,1,52,79]);saved[22]=4;saved[126]=215;saved[254]=1;
 saved[255]=63;saved.set([1,1,42,3,1,1],362);
 const d=await api.readLinkStats(saved);
 assert.equal(d.saved.cycles[3],215);
 assert.equal(d.saved.ch,52);
 assert.equal(api.runMode(d.saved),4);
 // Link14 stores the source in trace byte 7. A plain 0 is a legacy
 // Switch record. Steam must be distinguishable when read from any mode.
 for(let mode=0;mode<=12;mode++){
   saved[29]=0xa0|mode;
   const recorded=(await api.readLinkStats(saved)).saved;
   assert.equal(api.runMode(recorded),mode);
   if([0,1,3,10].includes(mode)){
     assert.match(recorded.trace,/USB queue timing unavailable/);
     assert.doesNotMatch(recorded.trace,/button queue overflows|sample to USB queue|No Switch reports/);
   }else{
     assert.match(recorded.trace,/Latest RF sample to USB queue/);
   }
 }
 saved[29]=0xad;
 assert.equal(api.runMode((await api.readLinkStats(saved)).saved),null);
 saved[29]=0;
 assert.equal(d.saved.link5.flags,63);
 assert.match(d.saved.trace,/480 µs/);
 assert.doesNotMatch(d.saved.trace,/Reply timing/);
 saved.set([1,2,3,9,0,0,20,1,0xc5,75],254+98);
 const timed=(await api.readLinkStats(saved)).saved.trace;
 assert.match(timed,/Reply timing/);
 assert.match(timed,/1500 µs/);
 assert.match(timed,/9 early closes \/ 197121 gated polls/);
 assert.match(timed,/276 valid F1 replies over 96 bytes/);
 assert.match(timed,/≤300 µs/);
 assert.match(timed,/controller 1, 3/);
 assert.match(d.saved.trace,/Emergency A activated/);
 assert.doesNotMatch(d.saved.trace,/Channel lock/);
 saved.set([10,46,255],407);
 saved.set([100,0,0,7,0,0],427);
 saved.set([14,0,5,0,2,0,8,0,1,0],445);
 const run=(await api.readLinkStats(saved)).saved;
 assert.equal(run.l6.evidence.mode,2);
 assert.equal(run.l6.evidence.resets,3);
 assert.match(run.trace,/255\+ after backup/);
 assert.match(run.trace,/7 \/ 100 \(7.00%\)/);
 assert.match(run.trace,/Off · 2 \/ 5/);
 assert.match(run.trace,/On · 1 \/ 8/);
 saved[430]=101;
 assert.equal((await api.readLinkStats(saved)).saved.l6,null);
 saved.fill(0,407);
 saved[365]=4;
 saved[2]=74;
 for(let i=0;i<8;i++)saved.set([2,22],407+24*i);
 saved.set([3,1,74],599);
 assert.match((await api.readLinkStats(saved)).saved.trace,/Pro Micro · Channel lock · Ch 74 · verified/);
 saved[365]=8;
 saved[601]=80|128;
 assert.match((await api.readLinkStats(saved)).saved.trace,/Raytac · Channel lock · Ch 80 · unverified/);
 saved[601]=0;
 assert.match((await api.readLinkStats(saved)).saved.trace,/Channel lock · Auto/);
 saved.fill(0,407);
 saved.set([4,18,9,0,2,0,1,0,3,0,1,0,1,0,4,0,0,0,0,0],407);
 for(let i=0;i<7;i++)saved.set([2,22],427+24*i);
 saved.set([3,1,0],595);
 const trace=(await api.readLinkStats(saved)).saved.trace;
 assert.match(trace,/Home · 9 \/ 2 \/ 1/);
 assert.match(trace,/Ch 2 · 3 \/ 1 \/ 1/);
 assert.match(trace,/Ch 80 · 4 \/ 0 \/ 0/);
 assert.match(trace,/Channel lock · Auto/);
 const legacy=report('0 min 30 s connected · Stutters 4 · Freezes 2',trace);
 assert.match(legacy.text,/Short hitches \(40–99 ms\) \/ connected min · 4\.00/);
 assert.match(legacy.text,/Backup Ch 2 · fresh \/ valid · 1 \/ 1 · 100\.00%/);
 assert.match(legacy.text,/Backup Ch 80 · fresh \/ valid · No samples/);
 assert.doesNotMatch(legacy.visible,/Return to home/);
 assert.doesNotMatch(legacy.text,/After Ch/);
 assert.doesNotMatch(report('2 min connected · Stutters 0 · Freezes 0',d.saved.trace).visible,/Backup channels/);
 saved.fill(0,427);
 saved[408]=22;
 saved.set([3,0,2,0],427);
 for(let i=0;i<7;i++)saved.set([2,22],431+24*i);
 saved.set([3,1,0],599);
 const revision=(await api.readLinkStats(saved)).saved.trace;
 assert.match(revision,/3 sent · 2 matching replies/);
 assert.match(revision,/12–999/);
 saved.fill(0,431);
 saved.set([5,46],407);
 saved.set([10,0,3,0,2,0,1,0],439);
 for(let i=0;i<6;i++)saved.set([2,22],455+24*i);
 saved.set([3,1,0],599);
 const timing=(await api.readLinkStats(saved)).saved.trace;
 assert.match(timing,/12–499/);
 assert.match(timing,/3 fresh . 10 retries .*1 fresh . 2 checked/);
 saved.set([6,22,1,0,0,0,2,0,0,0,4,0,0,0,3,0,2,0,1,0,1,0,0,0],455);
 const migration=(await api.readLinkStats(saved)).saved.trace;
 assert.match(migration,/1 after backup reply .*2 after retry burst .*4 E4 transmissions/);
 assert.match(migration,/Forward ACKs 3 .*verified on new primary 2 .*reversals 1 .*reverse ACKs 1 .*interrupted 0/);
 saved.set([7,22,3,0,0,0,7,0,0,0,1,0,0,0,2,0,0,0,4,0,0,0,50,0],479);
 const recovery=(await api.readLinkStats(saved)).saved.trace;
 assert.match(recovery,/Link9 rotation/);
 saved.set([8,22,5,0,0,0,2,0,0,0,1,0,0,0,245,1,88,2,0,0,4,0,0,0],503);
 const link10=(await api.readLinkStats(saved)).saved.trace;
 assert.match(link10,/5 targeted E1 arms.*2 E4 deferrals.*501 ms/);
 assert.match(link10,/longest 600 ms/);
 assert.match(link10,/v1 4/);
 saved.set([9,22,5,0,2,0,1,0,245,1,88,2,255,255,3,0,4,0,6,0,2,0,1,0],503);
 const link11=(await api.readLinkStats(saved)).saved.trace;
 assert.match(link11,/Empty E3 ACKs 65535[+] .*off primary 3 .*relay 4 .*fresh input 6/);
 assert.match(link11,/E7 requests 2 .*v1 1/);
 assert.match(recovery,/3 searches .*7 probes .*old primary 1 .*new primary 2/);
 assert.match(recovery,/combined rumble polls 50/);
 assert.doesNotMatch(recovery,/Link8 probe/);
 // Link12 and Link13 store the same rotation and evidence records.
 saved.fill(0,407);
 saved.set([5,46],407);
 saved.set([10,46],455);
 saved.set([3,1,0],503);
 const words=(at,...values)=>values.forEach((v,i)=>new DataView(saved.buffer).setUint16(at+2*i,v,true));
 words(415,8987,1982,164,7005,1671,3,684,666);
 words(439,1172,62,164,5,1111,1,3,1);
 const current=(await api.readLinkStats(saved)).saved.trace;
 assert.match(current,/E4 map setup · 684 sent · 666 matching replies/);
 assert.match(current,/Channel migrations/);
 const modern=report('75 min 1 s connected · Stutters 693 · Freezes 63 · Longest stutter 290 ms',current);
 assert.ok(modern.text.includes(current)); // Leave every raw line available.
 assert.match(modern.text,/Short hitches \(40–99 ms\) \/ connected min · 8\.40/);
 assert.match(modern.text,/Backup Ch 2 · fresh \/ valid · 164 \/ 1982 · 8\.27%/);
 assert.match(modern.text,/After Ch 80 · next home poll within 8 ms of backup poll start · fresh \/ checked · 1 \/ 3 · 33\.33%/);
 assert.match(modern.visible,/Short hitches \/ min\n8\.40/);
 assert.match(modern.visible,/Ch 80\n3 \/ 1671 · 0\.18%/);
 assert.match(modern.visible,/After Ch 2\n5 \/ 164 · 3\.05%/);
 assert.equal(modern.visible.match(/After Ch /g).length,2);
 words(415,65535,65535,65535,0,0,0);
 words(439,0,0,65535,400,0,0,0,0);
 const limited=(await api.readLinkStats(saved)).saved.trace;
 const capped=report('99 min 0 s connected · Stutters 65535 · Freezes 12',limited);
 assert.match(capped.text,/connected min · Counter limit/);
 assert.match(capped.text,/100\.00% \(first 65535 attempts\)/);
 assert.match(capped.visible,/0\.61% \(first 65535 checks\)/);
 assert.match(capped.visible,/After Ch 80\nNo samples/);
 const empty=report('0 min 0 s connected · Stutters 0 · Freezes 0',limited);
 assert.match(empty.visible,/Short hitches \/ min\nNo samples/);
 assert.doesNotMatch(empty.text+empty.visible,/NaN|Infinity/);
 assert.equal(writes.length,4);
 console.log('Archived session and radio clone round trip passed');
})().catch(e=>{console.error(e);process.exitCode=1;});

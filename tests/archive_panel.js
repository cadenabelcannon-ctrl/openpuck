const assert=require('node:assert/strict');
const html=require('node:fs').readFileSync('docs/index.html','utf8');
const src=html.split('<script>')[1].split('</script>')[0];
const slice=(a,b)=>src.slice(src.indexOf(a),src.indexOf(b,src.indexOf(a)));
const code=src.match(/const u16=.*;/)[0]+slice('function crc32(', 'const u32le=')+
  slice('async function archivePacket(', 'function buildBackup(')+
  slice('function parseStats(', 'function gapText(');
const writes=[];
let ack;
const api=new Function('send','readFrame',code+'; return {crc32,readLinkStats,restoreRadio,validateRadio}')(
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
 assert.equal(d.saved.link5.flags,63);
 assert.match(d.saved.trace,/Emergency A activated/);
 assert.doesNotMatch(d.saved.trace,/Channel lock/);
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
 saved.fill(0,427);
 saved[408]=22;
 saved.set([3,0,2,0],427);
 for(let i=0;i<7;i++)saved.set([2,22],431+24*i);
 saved.set([3,1,0],599);
 const revision=(await api.readLinkStats(saved)).saved.trace;
 assert.match(revision,/3 sent · 2 matching replies/);
 assert.match(revision,/12–999/);
 console.log('Archived session and radio clone round trip passed');
})().catch(e=>{console.error(e);process.exitCode=1;});

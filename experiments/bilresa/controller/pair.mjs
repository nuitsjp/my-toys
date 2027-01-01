import '@matter/main';
import {Environment,Logger,LogLevel,Seconds} from '@matter/general';
import {PeerSet,Ble} from '@matter/protocol';
import {CommissioningController} from '@project-chip/matter.js';
import {NodeJsBle} from '@matter/nodejs-ble';
import {QrPairingCodeCodec} from '@matter/types';
import {spawn} from 'node:child_process';
import {createInterface} from 'node:readline';
import fs from 'node:fs';
import path from 'node:path';
import {once} from 'node:events';
import {fileURLToPath} from 'node:url';
const state=process.env.MYTOYS_THREAD_STATE;
if(!state || !path.isAbsolute(state))throw Error('Set MYTOYS_THREAD_STATE to the absolute path of the Thread state directory');
const [q]=QrPairingCodeCodec.decode(fs.readFileSync(0,'utf8').trim());
if(q.vendorId!==4476||q.productId!==32768)throw Error('wrong remote');
const log=console.log;
const safe=(...args)=>{
 const s=args.join(' ').replace(/\x1b\[[0-9;]*m/g,'');
 const m=s.match(/Executing commissioning step [\d.]+: [a-zA-Z ._-]+/);
 if(m)log(m[0]);
};
console.log=console.info=console.warn=console.error=console.debug=safe;
Logger.level=LogLevel.INFO;
const env=Environment.default;
env.vars.set('storage.path',path.join(state,'controller'));
env.set(Ble,new NodeJsBle({environment:env}));
const controller=new CommissioningController({environment:{environment:env,id:'MyToys'},adminFabricLabel:'MyToys',autoConnect:false});
const host=spawn(fileURLToPath(new URL('../netprobe/out/monitor.exe',import.meta.url)),['--pair'],{cwd:state,windowsHide:true,stdio:['pipe','pipe','ignore']});
let port,service,timer,ok=false;
const ready=new Promise((resolve,reject)=>{
 host.once('error',reject);
 host.once('exit',c=>{log('host exit',c);reject(Error('host exited'))});
 createInterface({input:host.stdout}).on('line',line=>{
 if(line.startsWith('PRIVATE '))resolve(line.slice(8));
 else if(line.startsWith('PORT '))port=Number(line.slice(5));
 else if(line.startsWith('SERVICE ')){service=line.slice(8).toLowerCase();log('SRP service received')}
 else if(line==='OFFLINE')reject(Error('NanoC6 USB connection unavailable'));
 else if(/^(RADIO_|SEND_ERROR)/.test(line))log(line);
 });
});
function errors(e,depth=0){
 if(!e||depth>5)return;
 let msg=String(e.message||'').replace(/MT:[^\s]+|[0-9a-f]{16,}|\d{6,}/gi,'[omitted]').split('\n')[0];
 if(/passcode|dataset|secret|private key|pin code/i.test(msg))msg='redacted';
 log(e.constructor.name,msg.slice(0,190),e.stack?.split('\n').find(l=>l.includes(' at '))?.slice(0,145));
 errors(e.cause,depth+1);for(const nested of e.errors??[])errors(nested,depth+1);
}
try{
 const operationalDataset=await ready;
 await controller.start();
 log('controller started',controller.getCommissionedNodes().length);
 const peers=controller.node.env.get(PeerSet);
 timer=setInterval(()=>{
 if(!service)return;
 for(const peer of peers){
 const s=peer.service;
 if(!s.name.qname.toLowerCase().startsWith(service+'.')||s.addresses.size)continue;
 s.addresses.add({ip:'::1',port,type:'udp'});s.changed.emit();log('SRP relay attached');
 }
 },150);
 const id=await controller.commissionNode({passcode:q.passcode,discovery:{identifierData:{longDiscriminator:q.discriminator},discoveryCapabilities:{ble:true,onIpNetwork:false},timeout:Seconds(90)},commissioning:{regulatoryLocation:0,regulatoryCountryCode:'JP',threadNetwork:{operationalDataset}}},{connectNodeAfterCommissioning:false});
 log('COMMISSIONED',String(id),controller.getCommissionedNodes().length);ok=true;
}catch(e){errors(e)}
finally{
 clearInterval(timer);
 await controller.close().catch(e=>errors(e));
 if(host.pid && host.exitCode===null){host.stdin.end();await once(host,'exit')}
 process.exit(ok?0:1)
}

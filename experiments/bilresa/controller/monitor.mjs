import '@matter/main';
import {Environment,Logger,LogLevel} from '@matter/general';
import {PeerSet} from '@matter/protocol';
import {CommissioningController} from '@project-chip/matter.js';
import {spawn} from 'node:child_process';
import {createInterface} from 'node:readline';
import path from 'node:path';
import fs from 'node:fs';
import {fileURLToPath} from 'node:url';
const state=process.env.MYTOYS_THREAD_STATE;
if(!state || !path.isAbsolute(state))throw Error('Set MYTOYS_THREAD_STATE to the absolute path of the Thread state directory');
const audit=process.env.BILRESA_AUDIT;
const record=(...parts)=>{if(audit)fs.appendFileSync(audit,[new Date().toISOString(),...parts].join(' ')+'\n')};
const emit=(...v)=>{if(v[0]!=='EVENT')record(...v);process.stdout.write(v.join(' ')+'\n')};
Logger.level=LogLevel.FATAL;
const env=Environment.default;
env.vars.set('storage.path',path.join(state,'controller'));
const controller=new CommissioningController({environment:{environment:env,id:'MyToys'},adminFabricLabel:'MyToys',autoConnect:false});
const trace=stage=>emit('TRACE',stage);
trace('host_start');
const host=spawn(fileURLToPath(new URL('../netprobe/out/monitor.exe',import.meta.url)),[],{cwd:state,windowsHide:true,stdio:['pipe','pipe','ignore']});
let closing=false,port,subscribed=false;
async function finish(code){
 if(closing)return;
 closing=true;
 setTimeout(()=>process.exit(code),3000).unref();
 try{await controller.close()}catch{}
 host.stdin.end();
 if(host.exitCode!==null)process.exit(code);
}
process.stdin.resume();
process.stdin.once('end',()=>finish(0));
host.once('exit',()=>{if(closing)process.exit(0);emit('ERROR');finish(1)});
host.once('error',()=>finish(1));
const service=new Promise(resolve=>{
 createInterface({input:host.stdout}).on('line',line=>{
 if(line.startsWith('RCP '))trace('rcp_ready');
 if(line.startsWith('Restored dataset'))trace('dataset_loaded');
 const role=line.match(/^\d+ ms role=(\w+)$/);
 if(role)trace('thread_'+role[1]);
 if(line==='RADIO_SEND'||line==='RADIO_REPLY')trace(line);
 if(line.startsWith('SERVICE '))trace('service_found');
 if(line==='READY')emit('WAIT');
 if(line.startsWith('PORT '))port=Number(line.slice(5));
 if(line.startsWith('SERVICE '))resolve(line.slice(8).toLowerCase());
 });
});
try{
 trace('controller_start');await controller.start();trace('controller_ready');
 const name=await service;
 emit('CONNECT');
 const id=controller.getCommissionedNodes()[0];
 const peer=controller.node.env.get(PeerSet).for(controller.fabric.addressOf(id));
 if(!peer.service.name.qname.toLowerCase().startsWith(name+'.'))throw Error();
 peer.service.addresses.add({ip:'::1',port,type:'udp'});peer.service.changed.emit();
 trace('connect_start');
 const node=await controller.connectNode(id,{subscribeMinIntervalFloorSeconds:0});
 trace('connect_returned');
 node.events.stateChanged.on(s=>{trace('state_'+s);if(subscribed)emit(s===0?'LIVE':'CONNECT')});
 while(!node.isConnected)await new Promise(resolve=>setTimeout(resolve,100));
 trace('connected');
 const seen=new Set();
 const receive=({path:p,events})=>{

  for(const e of events){
   const key=String(e.eventNumber);
   if(seen.has(key))continue;
   seen.add(key);if(seen.size>1024)seen.delete(seen.values().next().value);
   record('EVENT',key,'EP',p.endpointId,'cluster',p.clusterId,'event',p.eventId,p.eventName);
   if(p.clusterId!==59||p.endpointId<1||p.endpointId>9)continue;
   const count=e.data?.currentNumberOfPressesCounted??e.data?.totalNumberOfPressesCounted??1;
   emit("EVENT",p.endpointId,p.eventName,key,count);
  }
 };
 const client=node.getInteractionClient();
 const values=new Map();
 const attr=(r,source)=>{
  const p=r.path;
  const key=[p.endpointId,p.clusterId,p.attributeId].join('/');
  const value=JSON.stringify(r.value,(_,v)=>typeof v==='bigint'?String(v):v);
  if(source!=='initial' && (source==='report'||values.get(key)!==value))
   record('ATTR',source,key,p.attributeName,values.get(key)===value?'same':'changed');
  values.set(key,value);
 };
 const paths=audit?{attributes:[{}],events:[{isUrgent:true}],attributeListener:r=>attr(r,'report')}:{events:[{clusterId:59,isUrgent:true}]};
 trace('subscribe_start');
 const sub=await client.subscribeMultipleAttributesAndEvents({...paths,minIntervalFloorSeconds:0,maxIntervalCeilingSeconds:60,keepSubscriptions:true,eventListener:receive});
 for(const report of sub.eventReports??[])for(const e of report.events)seen.add(String(e.eventNumber));
 if(audit){
  for(const r of sub.attributeReports??[])attr(r,'initial');
  const clusters=new Set([...values.keys()].map(k=>k.split('/')[1]));
  record('BASELINE',values.size,'attributes',clusters.size,'clusters',[...clusters].join(','),'maxInterval',sub.maxInterval);
  node.events.attributeChanged.on(r=>attr(r,'change'));
  const trigger=audit+'.read';
  setInterval(async()=>{
   if(!fs.existsSync(trigger)||closing)return;
   fs.unlinkSync(trigger);
   try{
    const res=await client.getMultipleAttributesAndEvents({attributes:[{}],events:[{}],eventFilters:[{eventMin:0n}]});
    for(const r of res.attributeReports)attr(r,'read');
    for(const r of res.eventReports)for(const e of r.events)if(!seen.has(String(e.eventNumber)))record('HISTORY',String(e.eventNumber),r.path.endpointId,r.path.clusterId,r.path.eventName);
    record('READ',res.attributeReports.length,'attributes',res.eventReports.length,'event reports','attrErrors',res.attributeStatus?.length??0,'eventErrors',res.eventStatus?.length??0);
   }catch(e){record('READ_ERROR',e.name)}
  },1000).unref();
 }
 node.events.eventTriggered.on(receive);
 subscribed=true;emit('LIVE');
}catch(e){trace('failure_'+e.name);emit('ERROR');await finish(1)}

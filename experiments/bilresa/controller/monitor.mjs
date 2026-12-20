import '@matter/main';
import {Environment,Logger,LogLevel,Seconds} from '@matter/general';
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
let closing=false,port,group=0,live=false;
async function finish(code){
 if(closing)return;
 closing=true;
 setTimeout(()=>process.exit(code),3000).unref();
 try{await controller.close()}catch{}
 host.stdin.end();
 if(host.exitCode!==null)process.exit(code);
}
function fail(error){
 trace('failure_'+error.name);emit('ERROR');return finish(1);
}
const commands=createInterface({input:process.stdin});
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
 const node=await controller.getNode(id);
 trace('connect_returned');
 node.events.stateChanged.on(s=>trace('state_'+s));
 // Configure the sustained subscription itself. An extra subscription would leave
 // matter.js's wildcard event path active, including after a reconnect.
 let attributes;
 async function subscribe(selected){
  group=selected;
  const endpoints=group ? [1,2,3].map(i=>({endpointId:3*(group-1)+i})) : [{}];
  attributes=group?[{endpointId:0},...endpoints]:[{}];
  const events=endpoints.map(ep=>({...ep,...(audit?{}:{clusterId:59}),isUrgent:true}));
  trace('subscribe_group_'+group);
  await node.node.set({network:{defaultSubscription:{
   attributes,events,
   minIntervalFloor:Seconds(0),maxIntervalCeiling:Seconds(60),keepSubscriptions:false
  }}});
 }
 await subscribe(0);
 node.connect();
 if(!node.remoteInitializationDone)await node.events.initializedFromRemote;
 trace('connected');
 const seen=new Set();
 const receive=({path:p,events})=>{

  for(const e of events){
   const key=String(e.eventNumber);
   if(seen.has(key))continue;
   seen.add(key);if(seen.size>1024)seen.delete(seen.values().next().value);
   record('EVENT',key,'EP',p.endpointId,'cluster',p.clusterId,'event',p.eventId,p.eventName);
   if(!live||p.clusterId!==59||p.endpointId<1||p.endpointId>9)continue;
   if(group && Math.ceil(p.endpointId/3)!==group)continue;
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
 if(audit){
  const baseline=await client.getMultipleAttributesAndEvents({attributes:[{}],events:[{}]});
  for(const report of baseline.eventReports)for(const e of report.events)seen.add(String(e.eventNumber));
  for(const r of baseline.attributeReports)attr(r,'initial');
  const clusters=new Set([...values.keys()].map(k=>k.split('/')[1]));
  record('BASELINE',values.size,'attributes',clusters.size,'clusters',[...clusters].join(','),'maxInterval',node.currentSubscriptionIntervalSeconds);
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
 async function status(active){
  if(closing)return;
  if(!active){live=false;emit('CONNECT');return}
  // Only diagnostics needs every attribute report, including unchanged values.
  // This subscription has no event paths and is replaced with the primary one.
  if(audit){
   await client.subscribeMultipleAttributesAndEvents({
    attributes,minIntervalFloorSeconds:0,maxIntervalCeilingSeconds:60,
    keepSubscriptions:true,attributeListener:r=>attr(r,'report')
   });
   if(!node.isConnected||closing)return;
  }
  live=true;emit('LIVE',group);
 }
 node.node.events.network.subscriptionStatusChanged.on(active=>{status(active).catch(fail)});
 await status(node.isConnected);
 commands.on('line',line=>{
  if(!live||!/^GROUP [0-3]$/.test(line))return;
  const requested=Number(line[6]);
  if(requested===group)return;
  live=false;
  subscribe(requested).catch(fail);
 });
}catch(e){await fail(e)}

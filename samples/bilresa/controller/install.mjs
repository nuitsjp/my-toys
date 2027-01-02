// One-time transfer from the existing fabric. The issuer's private key stays
// on Windows, and the operational private key is generated on the NanoC6.
import '@matter/main';
import {Environment, Logger, LogLevel} from '@matter/general';
import {FabricAuthority, Noc} from '@matter/protocol';
import {CommissioningController} from '@project-chip/matter.js';
import {spawn} from 'node:child_process';
import {once} from 'node:events';
import path from 'node:path';
import {createInterface} from 'node:readline';
import {fileURLToPath} from 'node:url';

const state = process.env.MYTOYS_THREAD_STATE;
if (!state || !path.isAbsolute(state)) throw Error('Set MYTOYS_THREAD_STATE to the registered state directory');
Logger.level = LogLevel.FATAL;
const env = Environment.default;
env.vars.set('storage.path', path.join(state, 'controller'));
const controller = new CommissioningController({
    environment: {environment: env, id: 'MyToys'}, adminFabricLabel: 'MyToys', autoConnect: false,
});

async function install() {
    const peers = controller.getCommissionedNodes();
    if (peers.length !== 1) throw Error('Expected one BILRESA');
    const fabric = controller.fabric;
    const ca = controller.node.env.get(FabricAuthority).ca;
    const root = Buffer.from(fabric.rootCert);
    if (!root.equals(Buffer.from(ca.rootCert)) || ca.icacCert?.byteLength) {
        throw Error('Expected a direct certificate from the existing controller authority');
    }
    const label = [fabric.globalId, peers[0]].map(n => n.toString(16).padStart(16, '0')).join('-');
    const helper = fileURLToPath(new URL('../netprobe/out/monitor.exe', import.meta.url));
    const usb = spawn(helper, ['--install'], {cwd: state, windowsHide: true, stdio: ['pipe', 'pipe', 'inherit']});
    const done = once(usb, 'exit');
    let installed = false;
    try {
        for await (const line of createInterface({input: usb.stdout})) {
            if (line === 'INSTALLED') installed = true;
            if (!line.startsWith('KEY ')) continue;
            const [, key, service] = line.split(' ');
            if (service?.toLowerCase() !== label || !/^04[0-9a-f]{128}$/.test(key)) {
                throw Error('Check BILRESA registration and public key');
            }
            const {caseAuthenticatedTags} = Noc.fromTlv(fabric.operationalCert).cert.subject;
            const noc = Buffer.from(await ca.generateNoc(Buffer.from(key,'hex'), fabric.fabricId,
                fabric.nodeId, caseAuthenticatedTags));
            const data = Buffer.alloc(46 + root.length + noc.length);
            data.writeBigUInt64BE(fabric.globalId, 0);
            data.writeBigUInt64BE(peers[0], 8);
            data.writeBigUInt64BE(fabric.nodeId, 16);
            data.writeUInt16BE(fabric.rootVendorId, 24);
            data.set(new Uint8Array(fabric.identityProtectionKey), 26);
            data.writeUInt16BE(root.length, 42);
            data.writeUInt16BE(noc.length, 44);
            data.set(root, 46);
            data.set(noc, 46 + root.length);
            usb.stdin.end('SETUP ' + data.toString('hex') + '\n');
            data.fill(0);
        }
    } finally {
        if (!usb.stdin.writableEnded) usb.stdin.end();
        const [code] = await done;
        if (code !== 0) installed = false;
    }
    return installed;
}

try {
    await controller.start();
    if (!await install()) throw Error('Controller installation failed');
    console.log('INSTALLED');
} catch (e) {
    // Never dump a request, certificate or storage value to a terminal.
    console.error('Installation failed. Check the registered fabric, USB port and --status.', e.name);
    process.exitCode = 1;
} finally {
    await controller.close();
}

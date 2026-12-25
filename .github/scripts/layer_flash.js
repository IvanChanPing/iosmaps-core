// Observe the published core app; never replace calls, results or render state.
// Push ABI: vk_renderer.cpp Push, 128 bytes; color[4] at 32, line[4] at 48.
let core = null;
let frame = 0;
let rows = new Map();
let copies = 0;
let pushes = 0;
const attached = new Set();
function ours(address) {
    // Every hook filters the original caller to this app's loaded core module.
    return core !== null && address.compare(core.base) >= 0 && address.compare(core.base.add(core.size)) < 0;
}
function hook(name, address) {
    // Module/dispatch callbacks install one observer per address. No replacement;
    // bounded colour summaries are emitted once per presentation, not per draw.
    // Invocation and Push offsets checked against build186 source; runtime proof
    // is the retained hook acknowledgments plus actual presentation messages.
    if (address === null || address.isNull()) return;
    const key = name + ':' + address;
    if (attached.has(key)) return;
    attached.add(key);
    if (name === 'vkCmdPushConstants') {
        Interceptor.attach(address, {onEnter(args) {
            if (!ours(this.returnAddress) || args[3].toUInt32() !== 0 || args[4].toUInt32() !== 128) return;
            pushes++;
            if (rows.size >= 128) return;
            const p = args[5];
            const values = [32, 36, 40, 44, 56, 60, 112, 116].map(n => p.add(n).readFloat());
            const k = values.join(',');
            const prior = rows.get(k);
            if (prior) prior.count++;
            else rows.set(k, {rgba: values.slice(0, 4), halfWidth: values[4], opacity: values[5], extra: values.slice(6), count: 1});
        }});
    } else if (name === 'vkCmdCopyBuffer') {
        Interceptor.attach(address, {onEnter() {if (ours(this.returnAddress)) copies++;}});
    } else if (name === 'vkQueuePresentKHR') {
        Interceptor.attach(address, {
            onEnter() {this.coreFrame = ours(this.returnAddress);},
            onLeave(result) {
                if (!this.coreFrame) return;
                send({event: 'present', time: Date.now(), frame: frame++, result: result.toInt32(), copies, pushes, rows: Array.from(rows.values())});
                rows = new Map(); copies = 0; pushes = 0;
            }
        });
    } else if (name === 'vkGetDeviceProcAddr' || name === 'vkGetInstanceProcAddr') {
        Interceptor.attach(address, {
            onEnter(args) {this.name = args[1].readUtf8String();},
            onLeave(result) {
                if (['vkCmdPushConstants', 'vkCmdCopyBuffer', 'vkQueuePresentKHR'].includes(this.name)) hook(this.name, result);
            }
        });
    }
    send({event: 'hook', name, address: address.toString()});
}
const observer = Process.attachModuleObserver({onAdded(module) {
    if (module.name === 'libiosmapscore.so') {
        core = module;
        send({event: 'core', name: module.name, base: module.base.toString(), size: module.size});
    }
    if (module.name === 'libvulkan.so') {
        for (const name of ['vkCmdPushConstants', 'vkCmdCopyBuffer', 'vkQueuePresentKHR', 'vkGetDeviceProcAddr', 'vkGetInstanceProcAddr']) {
            hook(name, module.findExportByName(name));
        }
    }
}});
send({event: 'ready', time: Date.now()});

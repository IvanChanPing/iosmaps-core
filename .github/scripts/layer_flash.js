// Observe the published core app; never replace calls, results or render state.
// Push ABI: vk_renderer.cpp Push, 128 bytes; color[4] at 32, line[4] at 48.
let core = null;
let frame = 0;
let rows = new Map();
let copies = 0;
let pushes = 0;
let unmaps = 0;
let renderStyle = null;
let updates = [];
const attached = new Set();
const callSites = new Set();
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
            // Correlate each original rendering call site with its native stack
            // once, before the per-frame row limit. Accurate unwinding uses the
            // original context; retain unresolved addresses without guessing.
            // The public capture artifact records these alongside frame rows.
            const caller = this.returnAddress.sub(core.base).toString();
            if (!callSites.has(caller)) {
                callSites.add(caller);
                send({event: 'callsite', caller, time: Date.now(), frames:
                    Thread.backtrace(this.context, Backtracer.ACCURATE).map(address => ({
                        address: address.toString(),
                        coreOffset: ours(address) ? address.sub(core.base).toString() : null,
                        symbol: DebugSymbol.fromAddress(address).toString()
                    }))});
            }
            if (rows.size >= 128) return;
            const p = args[5];
            const values = [32, 36, 40, 44, 56, 60, 112, 116].map(n => p.add(n).readFloat());
            const layout = args[1].toString();
            const k = layout + ':' + caller + ':' + values.join(',');
            const prior = rows.get(k);
            if (prior) prior.count++;
            else rows.set(k, {layout, caller, rgba: values.slice(0, 4), halfWidth: values[4], opacity: values[5], extra: values.slice(6), count: 1});
        }});
    } else if (name === 'vkCmdCopyBuffer') {
        Interceptor.attach(address, {onEnter() {if (ours(this.returnAddress)) copies++;}});
    } else if (name === 'vkUnmapMemory') {
        Interceptor.attach(address, {onEnter() {if (ours(this.returnAddress)) unmaps++;}});
    } else if (name === 'vkQueuePresentKHR') {
        Interceptor.attach(address, {
            onEnter() {this.coreFrame = ours(this.returnAddress);},
            onLeave(result) {
                if (!this.coreFrame) return;
                send({event: 'present', time: Date.now(), frame: frame++, result: result.toInt32(), renderStyle, updates, copies, unmaps, pushes, rows: Array.from(rows.values())});
                rows = new Map(); copies = 0; pushes = 0; unmaps = 0; updates = [];
            }
        });
    } else if (name === 'vkGetDeviceProcAddr' || name === 'vkGetInstanceProcAddr') {
        Interceptor.attach(address, {
            onEnter(args) {this.name = args[1].readUtf8String();},
            onLeave(result) {
                if (['vkCmdPushConstants', 'vkCmdCopyBuffer', 'vkQueuePresentKHR', 'vkUnmapMemory'].includes(this.name)) hook(this.name, result);
            }
        });
    }
    send({event: 'hook', name, address: address.toString()});
}
function bindDevice() {
    // Late attachment must observe the same pointers volkLoadDevice cached.
    // Getter source only returns loadedDevice; querying entry points changes no
    // Vulkan state. Verified getter/export against exact build186 ELF and volk.c.
    if (core === null) return;
    const vk = Process.findModuleByName('libvulkan.so');
    if (vk === null) return;
    const getDevice = new NativeFunction(core.getExportByName('volkGetLoadedDevice'), 'pointer', []);
    const device = getDevice();
    if (device.isNull()) return;
    const getProc = new NativeFunction(vk.getExportByName('vkGetDeviceProcAddr'), 'pointer', ['pointer', 'pointer']);
    for (const name of ['vkCmdPushConstants', 'vkCmdCopyBuffer', 'vkQueuePresentKHR', 'vkUnmapMemory']) {
        hook(name, getProc(device, Memory.allocUtf8String(name)));
    }
    send({event: 'device-bound', device: device.toString(), time: Date.now()});
}
const observer = Process.attachModuleObserver({onAdded(module) {
    if (module.name === 'libiosmapscore.so') {
        core = module;
        send({event: 'core', name: module.name, base: module.base.toString(), size: module.size});
        Interceptor.attach(module.getExportByName('volkLoadDevice'), {onLeave() {bindDevice();}});
        // Actual build186 exported C++ methods: reference/pointer arguments keep
        // their platform ABI. drawTiles(this, items&, int styleZoom, ...), and
        // TileId begins with uint8_t layer. No object offsets or return rewriting.
        // Retain original call-site/layout identities to distinguish other 128B
        // shader blocks from the map's Push structure during frame inspection.
        for (const entry of module.enumerateExports()) {
            if (entry.name.startsWith('_ZN7iosmaps4core10VkRenderer9drawTiles')) {
                Interceptor.attach(entry.address, {onEnter(args) {renderStyle = args[2].toInt32();}});
                send({event: 'native-bound', method: 'drawTiles'});
            }
            if (entry.name.startsWith('_ZN7iosmaps4core10VkRenderer10uploadTile')) {
                Interceptor.attach(entry.address, {onEnter(args) {
                    if (updates.length < 64) updates.push({event: 'upload-enter', layer: args[1].readU8(), time: Date.now()});
                }});
                send({event: 'native-bound', method: 'uploadTile'});
            }
        }
    }
    if (module.name === 'libvulkan.so') {
        for (const name of ['vkCmdPushConstants', 'vkCmdCopyBuffer', 'vkQueuePresentKHR', 'vkGetDeviceProcAddr', 'vkGetInstanceProcAddr']) {
            hook(name, module.findExportByName(name));
        }
    }
}});
bindDevice();
send({event: 'ready', time: Date.now()});

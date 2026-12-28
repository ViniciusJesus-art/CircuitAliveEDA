/* ESP IPC batching and electrical sampling contracts, without a native CPU. */
const assert = require('node:assert/strict');
const fs = require('node:fs'), path = require('node:path'), vm = require('node:vm');
const source = fs.readFileSync(path.resolve(__dirname, '../../../simulation/runtime/esp.js'), 'utf8');
function fixture(options = {}) {
  const calls = [], replies = [];
  const context = {__caEspCreate: () => ({exchange(text) {
    const request = JSON.parse(text); calls.push(request);
    if (request.op === 'network') return [];
    if (request.op === 'flash') return {flash: 'e9010203'};
    if (request.op === 'restart') return {version: 1};
    return {time: request.time, events: [], network: replies.shift() || []};
  }})};
  vm.runInNewContext(source, context);
  // EN is internal on the WEMOS profile.
  const device = context.createDevice({device: 'esp8266', pins: ['VCC', 'GND', 'GPIO2'],
    quantumSeconds: 1e-6, options, firmware: []});
  return {device, calls, replies};
}
const frame = {at: .0005, bytes: Array(14).fill(0)};
const f = fixture({staticInputs: ['GPIO2']});
assert.equal(f.device.networkExchange([], {connected: true}).length, 0);
f.replies.push([frame]);
f.device.prepareWindow(.001, []);
assert.equal(f.calls.at(-1).inputsHeld, true);
// A private execution reply must not publish its packet until networkExchange.
assert.equal(f.calls.length, 2);
let packets = f.device.networkExchange([], {connected: true});
assert.deepEqual(JSON.parse(JSON.stringify(packets)), [frame]);
assert.equal(f.calls.length, 2, 'empty polls reuse the execution reply');
assert.equal(f.device.networkExchange([], {connected: true}).length, 0, 'no duplicate packet');
f.device.networkExchange([frame.bytes], {connected: true});
assert.equal(f.calls.at(-1).op, 'network', 'received packets must reach the native CPU');
f.replies.push([frame]); f.device.prepareWindow(.002, []);
assert.equal(f.device.networkExchange([], {connected: false}).length, 0, 'disconnect drops pending traffic');
assert.equal(f.calls.at(-1).connected, false);
const dynamic = fixture();
dynamic.device.prepareWindow(.001, []);
assert.equal(dynamic.calls.at(-1).time, 1e-6);
assert.equal(dynamic.calls.at(-1).inputsHeld, false);
dynamic.device.prepareHeldWindow(.001, []);
assert.equal(dynamic.calls.at(-1).time, .001);
assert.equal(dynamic.calls.at(-1).inputsHeld, true);
const bounded = fixture({staticInputs: ['GPIO2']});
bounded.replies.push(Array(33).fill(frame));
assert.throws(() => bounded.device.prepareWindow(.001, []), /batch exceeds/);
console.log('ESP held inputs, WEMOS internal EN, bounded packet batching and disconnect passed.');
const upload = fixture({espIde: 1, waitForUpload: true, staticInputs: ['GPIO2']});
upload.device.prepareHeldWindow(.001, []);
assert.equal(upload.calls.length, 0, 'blank IDE board must not execute erased flash');
assert.equal(upload.device.programFirmware({operation: 'begin'}), 'e9010203');
upload.device.prepareHeldWindow(.002, []);
assert.equal(upload.calls.length, 1, 'upload halts native execution');
upload.device.programFirmware({operation: 'commit', imageHex: 'e9040506'});
assert.equal(upload.calls.at(-1).configuration.firmware, 'e9040506');
const restarted = upload.device.prepareHeldWindow(.003, []);
assert.equal(restarted.time, .003);
assert.equal(upload.calls.at(-1).time, .001, 'native epoch restarts while circuit time stays monotonic');
assert.equal(restarted.events[0].time, .002, 'GPIO release remains at the programming frontier');
upload.replies.push([{at: .0015, bytes: frame.bytes}]);
upload.device.prepareHeldWindow(.004, []);
assert.equal(upload.device.networkExchange([], {connected: true})[0].at, .0035);
upload.device.programFirmware({operation: 'begin'});
upload.device.programFirmware({operation: 'abort'});
assert.equal(upload.calls.at(-1).configuration.firmware, 'e9010203');
assert.throws(() => fixture().device.programFirmware({operation: 'begin'}), /disabled/);
console.log('ESP standard upload halt, hot restart, GPIO release, network epochs and abort passed.');

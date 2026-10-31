import assert from 'node:assert/strict';
import {readFile} from 'node:fs/promises';
import {createRequire} from 'node:module';
import {pathToFileURL} from 'node:url';
import path from 'node:path';

// Use real converter/exposes/reporting APIs, installed either locally or in a scratch directory.
const require = createRequire(import.meta.url);
const searchPaths = [process.env.HAIER_ZHC_DIR ?? process.cwd()];
let source = await readFile(new URL('../zigbee2mqtt/ckl-haier.mjs', import.meta.url), 'utf8');
source = source.replace(/'zigbee-herdsman-converters\/([^']+)'/g, (_, subpath) =>
    JSON.stringify(pathToFileURL(require.resolve(`zigbee-herdsman-converters/${subpath}`, {paths: searchPaths})).href));
source += '\n//# sourceURL=ckl-haier-converter-under-test.mjs';
const {default: definition, extraFrom, extraTo, climateTo, climateFrom, advancedTo, properties} = await import(`data:text/javascript;base64,${Buffer.from(source).toString('base64')}`);
const zhc = require(require.resolve('zigbee-herdsman-converters', {paths: searchPaths}));

const calls = [];
const cache = new Map([[0, 0], [2, 411], [3, 15], [4, 15], [5, 0]]);
const endpoint = {
    ID: 1,
    getClusterAttributeValue: (_, id) => cache.get(id),
    saveClusterAttributeKeyValue: (_, data) => {
        for (const [key, value] of Object.entries(data)) cache.set(properties[key]?.[0] ?? Number(key), value);
    },
    write: async (...args) => calls.push(['write', ...args]),
    command: async (...args) => calls.push(['command', ...args]),
    read: async (cluster, ids) => {
        calls.push(['read', cluster, ids]);
        return Object.fromEntries(ids.map((id) => [id, cache.get(id) ?? 0]));
    },
    bind: async (...args) => calls.push(['bind', ...args]),
    configureReporting: async (...args) => calls.push(['reporting', ...args]),
};
const device = {
    type: 'Router', modelID: 'CKL-Haier-Zigbee', manufacturerName: 'CKLabs', ieeeAddr: '0x00124b0000000001',
    endpoints: [endpoint], getEndpoint: () => endpoint, addCustomCluster: (...args) => calls.push(['register', ...args]),
};
const meta = {device};

assert.equal(definition.fromZigbee.every(Boolean), true);
assert.equal(definition.toZigbee.every(Boolean), true);
const flattened = (exposes) => exposes.flatMap((item) => item.features ? flattened(item.features) : [item]);
// ZHC prepares external converters with a dummy device before a live device is available.
for (const noDevice of [undefined, null, {}, {isDummyDevice: true}, {getEndpoint: () => undefined}, {getEndpoint: () => ({})},
    {isDummyDevice: true, getEndpoint: () => { throw new Error('Dummy devices have no endpoints'); }}]) {
    const defaults = flattened(definition.exposes(noDevice, {}));
    assert(defaults.some((item) => item.property === 'ac_online'));
    assert(defaults.some((item) => item.property === 'occupied_heating_setpoint' && item.value_step === 0.5));
}
const externalName = 'ckl-haier.mjs';
zhc.addExternalDefinition({...definition, externalConverterName: externalName});
let resolved;
try {
    resolved = await zhc.findByDevice(device);
    assert.equal(resolved.externalConverterName, externalName);
    assert.equal(resolved.model, definition.model);
    assert.deepEqual(resolved.fromZigbee, definition.fromZigbee);
} finally {
    zhc.removeExternalDefinitions(externalName);
}
let features = flattened(definition.exposes(device));
assert(features.some((item) => item.property === 'occupied_heating_setpoint' && item.value_step === 0.5));
assert(features.some((item) => item.property === 'steri_clean'));
assert(features.find((item) => item.property === 'preset').values.includes('sleep'));
assert(!features.find((item) => item.property === 'preset').values.includes('comfort'));
await resolved.configure(device, {ID: 1});
assert(calls.some(([name]) => name === 'register'));
assert(calls.some(([name, cluster]) => name === 'reporting' && cluster === 0xfc00));
assert(!calls.some(([name, cluster, attrs]) => name === 'reporting' && cluster === 0xfc00 && attrs.some((attr) => attr.attribute.ID === 0x64)));
for (const [name, cluster, attrs] of calls) {
    if (name === 'reporting' && cluster === 0xfc00) assert(attrs.every((attr) => Number.isInteger(attr.attribute.ID)));
    if (name === 'reporting' && cluster === 'hvacThermostat')
        assert(attrs.every((attr) => ['localTemp', 'systemMode', 'occupiedHeatingSetpoint', 'occupiedCoolingSetpoint'].includes(attr.attribute)));
}
await advancedTo.convertSet(endpoint, 'poll', true, meta);
await advancedTo.convertSet(endpoint, 'custom_message', '01:4d01:YES', meta);
assert.deepEqual(calls.at(-1), ['command', 0xfc00, 'custom_message', {ack: 0xa5, frame_type: 1, data: Buffer.from([0x4d, 1])}, {}]);
for (const value of ['01:4d0:YES', '00:4d01:YES', '01:4d01:yes', '01:4d01:NO', '01:gg:YES'])
    await assert.rejects(advancedTo.convertSet(endpoint, 'custom_message', value, meta));
await extraTo.convertSet(endpoint, 'preset', 'boost', meta);
assert.deepEqual(calls.at(-1), ['write', 0xfc00, {19: {value: 2, type: 0x30}}]);
await extraTo.convertSet(endpoint, 'beeper', false, meta);
assert.deepEqual(calls.at(-1), ['write', 0xfc00, {21: {value: 0, type: 0x10}}]);
await assert.rejects(extraTo.convertSet(endpoint, 'beeper', 'false', meta));
await assert.rejects(extraTo.convertSet(endpoint, 'self_clean', false, meta));
await assert.rejects(extraTo.convertSet(endpoint, 'preset', 'comfort', meta));
await assert.rejects(extraTo.convertSet(endpoint, 'humidity', 50, meta));
await climateTo.convertSet(endpoint, 'system_mode', 'cool', meta);
assert.deepEqual(calls.at(-1), ['write', 'hvacThermostat', {systemMode: 3}]);
await climateTo.convertSet(endpoint, 'occupied_heating_setpoint', 24.5, meta);
assert.deepEqual(calls.at(-1), ['write', 'hvacThermostat', {occupiedHeatingSetpoint: 2450}]);
for (const value of [NaN, Infinity, '24', 15, 31, 24.25])
    await assert.rejects(climateTo.convertSet(endpoint, 'occupied_heating_setpoint', value, meta));
cache.set(5, 1);
features = flattened(definition.exposes(device));
assert(features.find((item) => item.property === 'occupied_heating_setpoint').value_step === 1);
assert(!features.some((item) => item.property === 'steri_clean'));
await assert.rejects(climateTo.convertSet(endpoint, 'occupied_heating_setpoint', 24.5, meta));
await assert.rejects(extraTo.convertSet(endpoint, 'steri_clean', true, meta));
cache.set(5, 2);
features = flattened(definition.exposes(device));
assert(!features.some((item) => item.property === 'self_clean'));
assert.equal(features.find((item) => item.property === 'display').access & 2, 0);
await assert.rejects(climateTo.convertSet(endpoint, 'system_mode', 'cool', meta));
await assert.rejects(extraTo.convertSet(endpoint, 'display', true, meta));
await assert.rejects(advancedTo.convertSet(endpoint, 'custom_message', '01:4d01:YES', meta));
await extraTo.convertSet(endpoint, 'reset_protocol', true, meta);
cache.set(5, 0); cache.set(0, 1); cache.set(4, 23);
features = flattened(definition.exposes(device));
assert(!features.some((item) => item.property === 'beeper' || item.property === 'self_clean'));
assert(features.find((item) => item.property === 'preset').values.includes('comfort'));
await assert.rejects(extraTo.convertSet(endpoint, 'beeper', true, meta));
await assert.rejects(extraTo.convertSet(endpoint, 'preset', 'sleep', meta));
cache.set(2, 1);
await assert.rejects(climateTo.convertSet(endpoint, 'system_mode', 'cool', meta));
const decoded = extraFrom.convert({}, {data: {
    1: 1, 0x20: 5000, 0x21: -32768, 0x35: 0xffff, 0x37: 123, 0x38: 4095,
    0x40: 2, 0x51: 0x8000000000000001n, 0x64: Buffer.from([0x6d, 1]), preset: 4,
}});
assert.deepEqual(decoded, {ac_online: true, humidity: 50, outdoor_temperature: null, power: null,
    compressor_current: 12.3, expansion_valve_opening: 100, outdoor_fan: 'unavailable',
    active_alarms: '0x8000000000000001', raw_status: '6d01', preset: 'comfort'});
assert.equal(climateFrom.convert({}, {data: {localTemp: -32768}}, () => {}, {}, {}).local_temperature, null);

// Catch firmware/converter schema drift across every attribute, not just a few fixtures.
const header = await readFile(new URL('../main/haier_zigbee.h', import.meta.url), 'utf8');
const ids = [];
let next = 0;
for (const [, explicit] of header.matchAll(/CKL_ATTR_\w+(?:\s*=\s*(0x[0-9A-Fa-f]+))?/g)) {
    if (explicit) next = Number(explicit);
    ids.push(next++);
}
assert.deepEqual(Object.values(properties).map(([id]) => id), ids);
console.log(`Converter tests passed (zigbee-herdsman-converters ${require(path.join(require.resolve('zigbee-herdsman-converters/package.json', {paths: searchPaths}))).version})`);

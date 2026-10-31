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
const {default: definition, extraFrom, extraTo, climateTo, climateFrom, fanFrom, powerTo, advancedTo, properties} = await import(`data:text/javascript;base64,${Buffer.from(source).toString('base64')}`);
const zhc = require(require.resolve('zigbee-herdsman-converters', {paths: searchPaths}));
const {Zcl} = require(require.resolve('zigbee-herdsman', {paths: searchPaths}));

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
const fullOptions = {feature_profile: 'full'};
const meta = {device, options: fullOptions};
const basicMeta = {device, options: {}};

assert.equal(definition.fromZigbee.every(Boolean), true);
assert.equal(definition.toZigbee.every(Boolean), true);
const flattened = (exposes) => exposes.flatMap((item) => item.features ? flattened(item.features) : [item]);
// ZHC prepares external converters with a dummy device before a live device is available.
for (const noDevice of [undefined, null, {}, {isDummyDevice: true}, {getEndpoint: () => undefined}, {getEndpoint: () => ({})},
    {isDummyDevice: true, getEndpoint: () => { throw new Error('Dummy devices have no endpoints'); }}]) {
    const defaults = flattened(definition.exposes(noDevice, {}));
    assert(defaults.some((item) => item.property === 'ac_online'));
    assert(defaults.some((item) => item.property === 'occupied_cooling_setpoint' && item.value_step === 0.5));
    assert.doesNotThrow(() => definition.exposes(noDevice, fullOptions));
    assert(flattened(definition.exposes(noDevice, {climate_entity: true, temperature_step: 1}))
        .some((item) => item.property === 'occupied_cooling_setpoint' && item.value_step === 1));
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
// Everyday controls must work without requiring a room-temperature sensor or full diagnostics.
const basicFeatures = flattened(definition.exposes(device, {}));
assert.deepEqual(basicFeatures.map((item) => item.property), ['system_mode', 'occupied_cooling_setpoint', 'fan_mode',
    'preset', 'display', 'swing_vertical', 'swing_horizontal', 'vertical_airflow', 'horizontal_airflow',
    'quiet', 'beeper', 'eco', 'cleaning_status', 'self_clean', 'ac_power', 'ac_online']);
assert.deepEqual(basicFeatures.find((item) => item.property === 'system_mode').values, ['off', 'cool', 'fan_only', 'dry']);
assert.deepEqual(basicFeatures.find((item) => item.property === 'fan_mode').values, ['off', 'low', 'medium', 'high', 'auto']);
assert.deepEqual(basicFeatures.find((item) => item.property === 'preset').values, ['none', 'boost', 'sleep']);
assert.equal(basicFeatures.find((item) => item.property === 'display').label, 'AC display light');
for (const [key, label] of [['vertical_airflow', 'Up/down position'], ['horizontal_airflow', 'Side-to-side position']]) {
    const feature = basicFeatures.find((item) => item.property === key);
    assert.equal(feature.label, label);
    assert.deepEqual(feature.values, Object.values(properties[key][2]));
    assert(feature.access & 2);
}
assert.equal(basicFeatures.find((item) => item.property === 'self_clean').access, 2); // action, not retained state
for (const key of ['humidity', 'outdoor_temperature', 'power', 'health', 'steri_clean', 'raw_status'])
    assert(!basicFeatures.some((item) => item.property === key));
assert(!definition.exposes(device, {}).some((item) => item.type === 'climate')); // no automatically generated unknown room sensor
const basicClimate = flattened(definition.exposes(device, {climate_entity: true}));
assert.equal(basicClimate.find((item) => item.property === 'local_temperature').access, 1); // optional HA climate compatibility placeholder, not polled
assert.deepEqual(basicClimate.find((item) => item.property === 'system_mode').values, ['off', 'cool', 'fan_only', 'dry']);
assert.deepEqual(basicClimate.find((item) => item.property === 'swing_mode').values, ['off', 'vertical', 'horizontal', 'both']);
assert(basicClimate.some((item) => item.property === 'fan_mode'));
assert(basicClimate.some((item) => item.property === 'swing_vertical'));
assert(basicClimate.some((item) => item.property === 'beeper' && (item.access & 2)));
for (const key of ['vertical_airflow', 'horizontal_airflow']) assert(basicClimate.some((item) => item.property === key));
assert(flattened(definition.exposes(device, {room_temperature: true})).some((item) => item.property === 'local_temperature'));
assert(basicFeatures.find((item) => item.property === 'ac_power').access & 2);
await resolved.configure(device, {ID: 1});
assert(calls.some(([name, cl, attributes]) => name === 'read' && cl === 'hvacThermostat' && attributes.includes('systemMode') && attributes.includes('occupiedCoolingSetpoint')));
assert(calls.some(([name, cl]) => name === 'read' && cl === 'hvacFanCtrl'));
assert(calls.some(([name, cl]) => name === 'reporting' && cl === 'hvacFanCtrl'));
assert(calls.some(([name, cl]) => name === 'bind' && cl === 'hvacFanCtrl'));
assert(!calls.some(([name, cl, attributes]) => name === 'read' && cl === 'hvacThermostat' && attributes.includes('localTemp')));
for (const [name, cl, attributes] of calls) {
    if (name === 'reporting' && cl === 'hvacThermostat') assert(attributes.every((attr) => ['systemMode', 'occupiedCoolingSetpoint'].includes(attr.attribute)));
    if (name === 'reporting' && cl === 0xfc00) assert(attributes.every((attr) => [1, 0x10, 0x11, 0x13, 0x14, 0x15, 0x16, 0x17, 0x18, 0x1d, 0x1e, 0x1f].includes(attr.attribute.ID)));
}
for (const id of [0x11, 0x13, 0x14, 0x15, 0x16, 0x17, 0x18, 0x1d, 0x1e, 0x1f])
    assert(calls.some(([name, cl, attrs]) => name === 'reporting' && cl === 0xfc00 && attrs.some((attr) => attr.attribute.ID === id)));
// Mirror Z2M's strict converter selection after herdsman names the registered cluster.
const clusterDefinition = calls.find(([name]) => name === 'register')[2];
const customClusters = {cklHaier: clusterDefinition};
const registeredCluster = Zcl.Utils.getCluster(0xfc00, undefined, customClusters);
assert.equal(registeredCluster.name, 'cklHaier');
for (const [name, [id]] of Object.entries(properties)) assert.equal(Zcl.Utils.getClusterAttribute(registeredCluster, id).name, name);
assert.equal(Zcl.Utils.getClusterCommand(registeredCluster, 0).name, 'poll');
assert.equal(Zcl.Utils.getClusterCommand(registeredCluster, 1).name, 'custom_message');
const report = Zcl.Frame.create(Zcl.FrameType.GLOBAL, Zcl.Direction.SERVER_TO_CLIENT, true, undefined, 1, 'report', 0xfc00,
    [{attrId: 1, dataType: 0x10, attrData: 1}, {attrId: 0x10, dataType: 0x30, attrData: 1},
        {attrId: 0x1d, dataType: 0x10, attrData: 1}, {attrId: 0x1e, dataType: 0x10, attrData: 0},
        {attrId: 0x1f, dataType: 0x10, attrData: 1}, {attrId: 0x35, dataType: 0x21, attrData: 0xffff}], customClusters);
const parsedReport = Zcl.Frame.fromBuffer(0xfc00, report.header, report.toBuffer(), customClusters);
const reportData = Object.fromEntries(parsedReport.payload.map((entry) => [Zcl.Utils.getClusterAttribute(parsedReport.cluster, entry.attrId).name, entry.attrData]));
for (const reportedCluster of [registeredCluster.name, 0xfc00]) {
    const converters = resolved.fromZigbee.filter((converter) => converter.cluster === reportedCluster && converter.type.includes('attributeReport'));
    assert.equal(converters.length, 1);
    const decoded = converters[0].convert({}, {cluster: reportedCluster, device, endpoint, data: reportData}, () => {}, {});
    assert.deepEqual(decoded, {ac_online: true, swing_mode: 'vertical', swing_vertical: true, swing_horizontal: false, eco: true});
}
const customCommand = Zcl.Frame.create(Zcl.FrameType.SPECIFIC, Zcl.Direction.CLIENT_TO_SERVER, true, undefined, 2, 'custom_message', 0xfc00,
    {ack: 0xa5, frame_type: 1, data: Buffer.from([0x4d, 1])}, customClusters);
assert.deepEqual(customCommand.toBuffer().subarray(-5), Buffer.from([0xa5, 1, 2, 0x4d, 1]));
const decodeClimate = (data, options = {}) => climateFrom.convert({}, {device, data}, () => {}, options, {device});
assert.deepEqual(decodeClimate({systemMode: 0, occupiedCoolingSetpoint: 2400}),
    {system_mode: 'off', occupied_cooling_setpoint: 24, ac_power: 'OFF'});
assert.deepEqual(decodeClimate({systemMode: 3, occupiedCoolingSetpoint: 2450, localTemp: 0xffff}),
    {system_mode: 'cool', occupied_cooling_setpoint: 24.5, ac_power: 'ON'});
assert.equal(decodeClimate({occupiedHeatingSetpoint: 2300}).occupied_cooling_setpoint, 23);
assert.deepEqual(decodeClimate({systemMode: 8}), {system_mode: 'dry', ac_power: 'ON'});
assert.deepEqual(decodeClimate({systemMode: 7}), {system_mode: 'fan_only', ac_power: 'ON'});
assert.deepEqual(fanFrom.convert({}, {device, data: {fanMode: 2}}, () => {}, {}, {device}), {fan_mode: 'medium'});
assert.deepEqual(extraFrom.convert({}, {device, endpoint, data: {
    swing_mode: 3, swing_vertical: 1, swing_horizontal: 1, display: 0, quiet: 1, eco: 1, preset: 3,
    cleaning_status: 1, self_clean: 1, humidity: 5000,
}}, () => {}, {}), {swing_mode: 'both', display: false, preset: 'sleep', quiet: true,
    cleaning_status: 'self_clean', swing_vertical: true, swing_horizontal: true, eco: true});
for (const key of ['beeper', 0x15]) {
    for (const value of [0, 1])
        assert.deepEqual(extraFrom.convert({}, {device, endpoint, data: {[key]: value}}, () => {}, {}), {beeper: Boolean(value)});
}
for (const [vertical, horizontal] of [['vertical_airflow', 'horizontal_airflow'], [0x16, 0x17]])
    assert.deepEqual(extraFrom.convert({}, {device, endpoint, data: {[vertical]: 8, [horizontal]: 4}}, () => {}, {}),
        {vertical_airflow: 'down', horizontal_airflow: 'left'});
assert.equal(decodeClimate({localTemp: 0}).local_temperature, undefined); // models with zero placeholders are not fake 0 C sensors
assert.equal(decodeClimate({systemMode: 3}, {climate_entity: true}).local_temperature, null);
// Never round a confirmed AC report just to match the configured UI step.
assert.equal(decodeClimate({occupiedCoolingSetpoint: 2450}, {climate_entity: true, temperature_step: 1}).occupied_cooling_setpoint, 24.5);
await powerTo.convertSet(endpoint, 'ac_power', 'ON', basicMeta);
assert.deepEqual(calls.at(-1), ['write', 'hvacThermostat', {systemMode: 3}]);
await powerTo.convertSet(endpoint, 'ac_power', 'OFF', basicMeta);
assert.deepEqual(calls.at(-1), ['write', 'hvacThermostat', {systemMode: 0}]);
await climateTo.convertSet(endpoint, 'occupied_cooling_setpoint', 24.5, basicMeta);
assert.deepEqual(calls.at(-1), ['write', 'hvacThermostat', {occupiedCoolingSetpoint: 2450}]);

// The same step must reach standalone HA numbers and both basic/full climate entities.
assert.deepEqual(definition.options.find((item) => item.property === 'temperature_step').values, [0.5, 1]);
const temperatureProfiles = [{}, {climate_entity: true, room_temperature: false}, fullOptions];
const setpoints = [['occupied_heating_setpoint', 'occupiedHeatingSetpoint'], ['occupied_cooling_setpoint', 'occupiedCoolingSetpoint']];
// Decreases must send the absolute lower target, not a delta or an unchanged value.
for (const [key, attribute] of setpoints) {
    for (const target of [26, 22, 21, 30, 16]) {
        await climateTo.convertSet(endpoint, key, target, {device, options: {temperature_step: 1}});
        assert.deepEqual(calls.at(-1), ['write', 'hvacThermostat', {[attribute]: target * 100}]);
        const thermostat = Zcl.Utils.getCluster('hvacThermostat');
        const write = Zcl.Frame.create(Zcl.FrameType.GLOBAL, Zcl.Direction.CLIENT_TO_SERVER, true, undefined, 3, 'write', 'hvacThermostat',
            [{attrId: Zcl.Utils.getClusterAttribute(thermostat, attribute).ID, dataType: 0x29, attrData: target * 100}]);
        const parsed = Zcl.Frame.fromBuffer(0x0201, write.header, write.toBuffer());
        assert.equal(parsed.payload[0].attrData, target * 100);
    }
}
for (const protocol of [0, 1]) {
    cache.set(0, protocol);
    for (const method of [0, 1, 2]) {
        cache.set(5, method);
        for (const profile of temperatureProfiles) {
            for (const configuredStep of [undefined, 0.5, 1]) {
                const options = {...profile, temperature_step: configuredStep};
                const target = flattened(definition.exposes(device, options)).find((item) => item.property.endsWith('_setpoint'));
                assert.equal(target.value_min, 16);
                assert.equal(target.value_max, 30);
                assert.equal(target.value_step, protocol === 0 && method === 1 ? 1 : (configuredStep ?? 0.5));
                assert.equal(Boolean(target.access & 2), method !== 2);
            }
            for (const [key, attribute] of setpoints) {
                const wholeMeta = {device, options: {...profile, temperature_step: 1}};
                if (method === 2) {
                    const before = calls.length;
                    await assert.rejects(climateTo.convertSet(endpoint, key, 24.5, wholeMeta), /monitor-only/);
                    assert.equal(calls.length, before);
                    continue;
                }
                for (const [requested, expected] of [[16, 1600], [16.49, 1600], [16.5, 1700], [24, 2400],
                    [24.25, 2400], [24.5, 2500], [24.99, 2500], [29.5, 3000], [30, 3000]]) {
                    const before = calls.length;
                    assert.equal(await climateTo.convertSet(endpoint, key, requested, wholeMeta), undefined); // no optimistic state
                    assert.equal(calls.length, before + 1);
                    assert.deepEqual(calls.at(-1), ['write', 'hvacThermostat', {[attribute]: expected}]);
                }
                // Reject before rounding: e.g. 15.99 must not become a valid 16 C write.
                for (const value of [NaN, Infinity, -Infinity, '24', null, undefined, true, {}, [], 15.99, 30.01]) {
                    const before = calls.length;
                    await assert.rejects(climateTo.convertSet(endpoint, key, value, wholeMeta), /Setpoint must be/);
                    assert.equal(calls.length, before);
                }
                for (const configuredStep of [undefined, 0.5]) {
                    const halfMeta = {device, options: {...profile, temperature_step: configuredStep}};
                    const before = calls.length;
                    if (protocol === 0 && method === 1) {
                        await assert.rejects(climateTo.convertSet(endpoint, key, 24.5, halfMeta), /1 C steps/);
                        assert.equal(calls.length, before); // 0.5 cannot bypass the single-control restriction
                    } else {
                        await climateTo.convertSet(endpoint, key, 24.5, halfMeta);
                        assert.deepEqual(calls.at(-1), ['write', 'hvacThermostat', {[attribute]: 2450}]);
                    }
                    const after = calls.length;
                    await assert.rejects(climateTo.convertSet(endpoint, key, 24.25, halfMeta));
                    assert.equal(calls.length, after); // default behavior remains strict
                }
            }
        }
    }
}
cache.set(0, 0); cache.set(5, 0);
for (const temperature_step of [0, 0.25, 2, '1', null, NaN]) {
    assert.throws(() => definition.exposes(device, {temperature_step}), /temperature_step must be/);
    const before = calls.length;
    await assert.rejects(climateTo.convertSet(endpoint, 'occupied_cooling_setpoint', 24, {device, options: {temperature_step}}),
        /temperature_step must be/);
    assert.equal(calls.length, before);
}

await assert.rejects(powerTo.convertSet(endpoint, 'ac_power', '', basicMeta));
await assert.rejects(climateTo.convertSet(endpoint, 'system_mode', 'heat', basicMeta));
await climateTo.convertSet(endpoint, 'system_mode', 'dry', basicMeta);
assert.deepEqual(calls.at(-1), ['write', 'hvacThermostat', {systemMode: 8}]);
for (const protocol of [0, 1]) {
    cache.set(0, protocol);
    const before = calls.length;
    assert.equal(await climateTo.convertSet(endpoint, 'system_mode', 'fan_only', basicMeta), undefined);
    assert.equal(calls.length, before + 1);
    assert.deepEqual(calls.at(-1), ['write', 'hvacThermostat', {systemMode: 7}]);
}
cache.set(0, 0);
cache.set(2, 265); // firmware may explicitly disallow fan-only on a particular unit
assert(!flattened(definition.exposes(device, {})).find((item) => item.property === 'system_mode').values.includes('fan_only'));
const beforeFanOnly = calls.length;
await assert.rejects(climateTo.convertSet(endpoint, 'system_mode', 'fan_only', basicMeta), /Unsupported mode/);
assert.equal(calls.length, beforeFanOnly);
cache.set(2, 411);
for (const [speed, raw] of Object.entries({off: 0, low: 1, medium: 2, high: 3, auto: 5})) {
    assert.equal(await climateTo.convertSet(endpoint, 'fan_mode', speed, basicMeta), undefined);
    assert.deepEqual(calls.at(-1), ['write', 'hvacFanCtrl', {fanMode: raw}]);
}
await assert.rejects(climateTo.convertSet(endpoint, 'fan_mode', 'turbo', basicMeta));
for (const [key, id] of [['display', 0x11], ['quiet', 0x14], ['beeper', 0x15], ['swing_vertical', 0x1d], ['swing_horizontal', 0x1e], ['eco', 0x1f]]) {
    for (const value of [true, false]) {
        assert.equal(await extraTo.convertSet(endpoint, key, value, basicMeta), undefined);
        assert.deepEqual(calls.at(-1), ['write', 0xfc00, {[id]: {value: Number(value), type: 0x10}}]);
    }
    await assert.rejects(extraTo.convertSet(endpoint, key, 'false', basicMeta));
}
await extraTo.convertGet(endpoint, 'beeper');
assert.deepEqual(calls.at(-1), ['read', 0xfc00, [0x15]]);
for (const key of ['vertical_airflow', 'horizontal_airflow']) {
    const [id, type, values] = properties[key];
    for (const [raw, value] of Object.entries(values)) {
        const before = calls.length;
        assert.equal(await extraTo.convertSet(endpoint, key, value, basicMeta), undefined);
        assert.equal(calls.length, before + 1); // exactly one axis attribute, no optimistic combined state
        assert.deepEqual(calls.at(-1), ['write', 0xfc00, {[id]: {value: Number(raw), type}}]);
    }
    const before = calls.length;
    await assert.rejects(extraTo.convertSet(endpoint, key, 'unsupported_position', basicMeta), /Invalid/);
    assert.equal(calls.length, before);
    await extraTo.convertGet(endpoint, key);
    assert.deepEqual(calls.at(-1), ['read', 0xfc00, [id]]);
}
for (const [value, raw] of [['none', 0], ['boost', 2], ['sleep', 3]]) {
    await extraTo.convertSet(endpoint, 'preset', value, basicMeta);
    assert.deepEqual(calls.at(-1), ['write', 0xfc00, {19: {value: raw, type: 0x30}}]);
}
for (const value of ['away', 'comfort', 'eco', 'turbo']) await assert.rejects(extraTo.convertSet(endpoint, 'preset', value, basicMeta));
await extraTo.convertSet(endpoint, 'self_clean', true, basicMeta);
assert.deepEqual(calls.at(-1), ['write', 0xfc00, {25: {value: 1, type: 0x10}}]);
await assert.rejects(extraTo.convertSet(endpoint, 'self_clean', false, basicMeta));
await assert.rejects(extraTo.convertSet(endpoint, 'steri_clean', true, basicMeta));
await assert.rejects(extraTo.convertSet(endpoint, 'health', true, basicMeta));
await assert.rejects(advancedTo.convertSet(endpoint, 'custom_message', '01:4d01:YES', basicMeta));
await extraTo.convertSet(endpoint, 'swing_mode', 'on', basicMeta);
assert.deepEqual(calls.at(-1), ['write', 0xfc00, {16: {value: 1, type: 0x30}}]);
await extraTo.convertSet(endpoint, 'swing_mode', 'on', {device, options: {swing_axis: 'horizontal'}});
assert.deepEqual(calls.at(-1), ['write', 0xfc00, {16: {value: 2, type: 0x30}}]);
await extraTo.convertSet(endpoint, 'swing_mode', 'off', basicMeta);
assert.deepEqual(calls.at(-1), ['write', 0xfc00, {16: {value: 0, type: 0x30}}]);
for (const [value, raw] of [['vertical', 1], ['horizontal', 2], ['both', 3]]) {
    await extraTo.convertSet(endpoint, 'swing_mode', value, basicMeta);
    assert.deepEqual(calls.at(-1), ['write', 0xfc00, {16: {value: raw, type: 0x30}}]);
}
cache.set(3, 9); // off/both-only models do not pretend to support independent axes
let restricted = flattened(definition.exposes(device, {}));
assert(!restricted.some((item) => ['swing_vertical', 'swing_horizontal'].includes(item.property)));
assert.deepEqual(restricted.find((item) => item.property === 'swing_mode').values, ['off', 'both']);
await assert.rejects(extraTo.convertSet(endpoint, 'swing_mode', 'vertical', basicMeta));
cache.set(3, 3);
restricted = flattened(definition.exposes(device, {}));
assert(restricted.some((item) => item.property === 'swing_vertical'));
assert(!restricted.some((item) => item.property === 'swing_horizontal'));
cache.set(3, 15);
cache.set(4, 1);
assert.deepEqual(flattened(definition.exposes(device, {})).find((item) => item.property === 'preset').values, ['none']);
await assert.rejects(extraTo.convertSet(endpoint, 'preset', 'boost', basicMeta));
cache.set(4, 15);
cache.set(5, 1);
assert(!flattened(definition.exposes(device, {})).some((item) => item.property === 'eco'));
assert(flattened(definition.exposes(device, {})).some((item) => item.property === 'beeper' && (item.access & 2)));
await extraTo.convertSet(endpoint, 'beeper', false, basicMeta);
assert.deepEqual(calls.at(-1), ['write', 0xfc00, {21: {value: 0, type: 0x10}}]);
for (const [key, value] of [['vertical_airflow', 'down'], ['horizontal_airflow', 'left']]) {
    assert(flattened(definition.exposes(device, {})).some((item) => item.property === key && (item.access & 2)));
    await extraTo.convertSet(endpoint, key, value, basicMeta);
}
await assert.rejects(extraTo.convertSet(endpoint, 'eco', true, basicMeta), /group control/);
cache.set(5, 2);
assert(!(flattened(definition.exposes(device, {})).find((item) => item.property === 'ac_power').access & 2));
await assert.rejects(powerTo.convertSet(endpoint, 'ac_power', 'ON', basicMeta));
for (const key of ['display', 'quiet', 'beeper', 'eco', 'swing_vertical', 'swing_horizontal']) {
    assert(!(flattened(definition.exposes(device, {})).find((item) => item.property === key).access & 2));
    await assert.rejects(extraTo.convertSet(endpoint, key, true, basicMeta), /monitor-only/);
}
for (const [key, value] of [['vertical_airflow', 'down'], ['horizontal_airflow', 'left']]) {
    assert(!(flattened(definition.exposes(device, {})).find((item) => item.property === key).access & 2));
    await assert.rejects(extraTo.convertSet(endpoint, key, value, basicMeta), /monitor-only/);
}
assert(!flattened(definition.exposes(device, {})).some((item) => item.property === 'self_clean'));
await assert.rejects(extraTo.convertSet(endpoint, 'self_clean', true, basicMeta), /monitor-only/);
await assert.rejects(climateTo.convertSet(endpoint, 'fan_mode', 'auto', basicMeta), /monitor-only/);
cache.set(5, 0);
cache.set(0, 1);
restricted = flattened(definition.exposes(device, {}));
assert.deepEqual(restricted.find((item) => item.property === 'preset').values, ['none', 'boost']);
for (const key of ['quiet', 'beeper', 'eco', 'self_clean', 'cleaning_status', 'vertical_airflow', 'horizontal_airflow']) assert(!restricted.some((item) => item.property === key));
for (const key of ['quiet', 'beeper', 'eco', 'self_clean', 'vertical_airflow', 'horizontal_airflow']) await assert.rejects(extraTo.convertSet(endpoint, key, true, basicMeta), /requires hOn/);
await assert.rejects(extraTo.convertSet(endpoint, 'preset', 'sleep', basicMeta));
calls.length = 0;
await definition.configure(device, {ID: 1});
for (const [name, cl, attributes] of calls) {
    if (name === 'reporting' && cl === 0xfc00)
        assert(attributes.every((attr) => [1, 0x10, 0x11, 0x13, 0x1d, 0x1e].includes(attr.attribute.ID)));
}
for (const id of [0x1d, 0x1e]) assert(calls.some(([name, cl, attrs]) => name === 'reporting' && cl === 0xfc00 && attrs.some((attr) => attr.attribute.ID === id)));
cache.set(0, 0);
calls.length = 0;
await definition.onEvent({type: 'start', data: {device, options: fullOptions}});
let features = flattened(definition.exposes(device, fullOptions));
assert.equal(features.filter((item) => item.property === 'beeper').length, 1);
for (const key of ['vertical_airflow', 'horizontal_airflow']) assert.equal(features.filter((item) => item.property === key).length, 1);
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
features = flattened(definition.exposes(device, fullOptions));
assert(features.find((item) => item.property === 'occupied_heating_setpoint').value_step === 1);
assert(!features.some((item) => item.property === 'steri_clean'));
await assert.rejects(climateTo.convertSet(endpoint, 'occupied_heating_setpoint', 24.5, meta));
await assert.rejects(extraTo.convertSet(endpoint, 'steri_clean', true, meta));
cache.set(5, 2);
features = flattened(definition.exposes(device, fullOptions));
assert(!features.some((item) => item.property === 'self_clean'));
assert.equal(features.find((item) => item.property === 'display').access & 2, 0);
await assert.rejects(climateTo.convertSet(endpoint, 'system_mode', 'cool', meta));
await assert.rejects(extraTo.convertSet(endpoint, 'display', true, meta));
await assert.rejects(advancedTo.convertSet(endpoint, 'custom_message', '01:4d01:YES', meta));
await extraTo.convertSet(endpoint, 'reset_protocol', true, meta);
cache.set(5, 0); cache.set(0, 1); cache.set(4, 23);
features = flattened(definition.exposes(device, fullOptions));
assert(!features.some((item) => item.property === 'beeper' || item.property === 'self_clean'));
assert(features.find((item) => item.property === 'preset').values.includes('comfort'));
await assert.rejects(extraTo.convertSet(endpoint, 'beeper', true, meta));
await assert.rejects(extraTo.convertSet(endpoint, 'preset', 'sleep', meta));
cache.set(2, 1);
await assert.rejects(climateTo.convertSet(endpoint, 'system_mode', 'cool', meta));
const decoded = extraFrom.convert({}, {data: {
    1: 1, 0x20: 5000, 0x21: -32768, 0x35: 0xffff, 0x37: 123, 0x38: 4095,
    0x40: 2, 0x51: 0x8000000000000001n, 0x64: Buffer.from([0x6d, 1]), preset: 4,
}}, () => {}, fullOptions);
assert.deepEqual(decoded, {ac_online: true, humidity: 50, outdoor_temperature: null, power: null,
    compressor_current: 12.3, expansion_valve_opening: 100, outdoor_fan: 'unavailable',
    active_alarms: '0x8000000000000001', raw_status: '6d01', preset: 'comfort'});
assert.equal(climateFrom.convert({}, {data: {localTemp: -32768}}, () => {}, fullOptions, {}).local_temperature, null);
assert.equal(decodeClimate({localTemp: 2450}, {feature_profile: 'full', room_temperature: false}).local_temperature, null);
assert.equal(decodeClimate({localTemp: 2450}, fullOptions).local_temperature, 24.5);
cache.set(0, 0); cache.set(2, 411); cache.set(3, 15); cache.set(4, 15); cache.set(5, 0);
let changed = 0;
await definition.onEvent({type: 'deviceOptionsChanged', data: {device, options: {}, deviceExposesChanged: () => ++changed}});
assert.equal(changed, 1);
assert.deepEqual(flattened(definition.exposes(device)).map((item) => item.property), basicFeatures.map((item) => item.property));
const homekitOptions = {feature_profile: 'basic', climate_entity: true, room_temperature: false, temperature_step: 1};
await definition.onEvent({type: 'deviceOptionsChanged', data: {device, options: homekitOptions, deviceExposesChanged: () => ++changed}});
assert.equal(changed, 2);
assert(definition.exposes(device).some((item) => item.type === 'climate'));
assert.equal(flattened(definition.exposes(device)).find((item) => item.property === 'occupied_cooling_setpoint').value_step, 1);
await climateTo.convertSet(endpoint, 'occupied_cooling_setpoint', 24.5, {device}); // cached options fallback
assert.deepEqual(calls.at(-1), ['write', 'hvacThermostat', {occupiedCoolingSetpoint: 2500}]);
await climateTo.convertSet(endpoint, 'occupied_cooling_setpoint', 24.5, basicMeta); // explicit options override cache
assert.deepEqual(calls.at(-1), ['write', 'hvacThermostat', {occupiedCoolingSetpoint: 2450}]);
await definition.onEvent({type: 'stop', data: {ieeeAddr: device.ieeeAddr}});
assert.equal(flattened(definition.exposes(device)).find((item) => item.property === 'occupied_cooling_setpoint').value_step, 0.5);
await definition.onEvent({type: 'start', data: {device, options: homekitOptions}});
assert.equal(flattened(definition.exposes(device)).find((item) => item.property === 'occupied_cooling_setpoint').value_step, 1);
await definition.onEvent({type: 'stop', data: {ieeeAddr: device.ieeeAddr}});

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

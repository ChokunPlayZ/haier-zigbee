// External converter for Zigbee2MQTT. Copy to data/external_converters/.
// Add custom model names to zigbeeModel below after using the firmware's `model` command.
// Default: basic sensorless Off/Cool controls. Set the Z2M device option feature_profile: full for advanced models.
import * as exposes from 'zigbee-herdsman-converters/lib/exposes';
import * as fz from 'zigbee-herdsman-converters/converters/fromZigbee';
import * as reporting from 'zigbee-herdsman-converters/lib/reporting';
import * as store from 'zigbee-herdsman-converters/lib/store';

const e = exposes.presets;
const ea = exposes.access;
const cluster = 0xfc00;
const clusterName = 'cklHaier';
const modes = ['off', 'auto', undefined, 'cool', 'heat', undefined, undefined, 'fan_only', 'dry'];
// [attribute, ZCL type, enum values (or null), scale, unknown sentinel]
export const properties = {
    protocol: [0x00, 0x30, ['hon', 'smartair2']],
    ac_online: [0x01, 0x10],
    supported_modes: [0x02, 0x19],
    supported_swings: [0x03, 0x18],
    supported_presets: [0x04, 0x18],
    control_method: [0x05, 0x30, ['group', 'single', 'monitor']],
    swing_mode: [0x10, 0x30, ['off', 'vertical', 'horizontal', 'both']],
    display: [0x11, 0x10],
    health: [0x12, 0x10],
    preset: [0x13, 0x30, ['none', 'away', 'boost', 'sleep', 'comfort']],
    quiet: [0x14, 0x10],
    beeper: [0x15, 0x10],
    vertical_airflow: [0x16, 0x30, {1: 'health_up', 2: 'max_up', 3: 'health_down', 4: 'up', 6: 'center', 8: 'down', 10: 'max_down', 12: 'auto', 14: 'auto_special'}],
    horizontal_airflow: [0x17, 0x30, {0: 'center', 3: 'max_left', 4: 'left', 5: 'right', 6: 'max_right', 7: 'auto'}],
    cleaning_status: [0x18, 0x30, ['none', 'self_clean', 'steri_clean']],
    self_clean: [0x19, 0x10],
    steri_clean: [0x1a, 0x10],
    power_toggle: [0x1b, 0x10],
    reset_protocol: [0x1c, 0x10],
    humidity: [0x20, 0x21, null, 100, 0xffff],
    outdoor_temperature: [0x21, 0x29, null, 100, -32768],
    error_code: [0x22, 0x20, null, 1, 0xff],
    indoor_coil_temperature: [0x30, 0x29, null, 100, -32768],
    outdoor_coil_temperature: [0x31, 0x29, null, 100, -32768],
    outdoor_defrost_temperature: [0x32, 0x29, null, 100, -32768],
    outdoor_in_air_temperature: [0x33, 0x29, null, 100, -32768],
    outdoor_out_air_temperature: [0x34, 0x29, null, 100, -32768],
    power: [0x35, 0x21, null, 1, 0xffff],
    compressor_frequency: [0x36, 0x21, null, 1, 0xffff],
    compressor_current: [0x37, 0x21, null, 10, 0xffff],
    expansion_valve_opening: [0x38, 0x21, null, 40.95, 0xffff],
    outdoor_fan: [0x40, 0x30, ['off', 'on', 'unavailable']],
    defrost: [0x41, 0x30, ['off', 'on', 'unavailable']],
    compressor: [0x42, 0x30, ['off', 'on', 'unavailable']],
    indoor_fan: [0x43, 0x30, ['off', 'on', 'unavailable']],
    four_way_valve: [0x44, 0x30, ['off', 'on', 'unavailable']],
    indoor_electric_heating: [0x45, 0x30, ['off', 'on', 'unavailable']],
    alarm_count: [0x50, 0x20, null, 1, 0xff],
    active_alarms: [0x51, 0x1f],
    alarm_sequence: [0x52, 0x23],
    status_sequence: [0x53, 0x23],
    appliance_name: [0x60, 0x42],
    protocol_version: [0x61, 0x42],
    software_version: [0x62, 0x42],
    hardware_version: [0x63, 0x42],
    raw_status: [0x64, 0x41],
    custom_reply_type: [0x65, 0x20],
    custom_reply: [0x66, 0x41],
    custom_reply_sequence: [0x67, 0x23],
};
const actions = ['self_clean', 'steri_clean', 'power_toggle', 'reset_protocol'];
const writable = ['swing_mode', 'display', 'health', 'preset', 'quiet', 'beeper', 'vertical_airflow', 'horizontal_airflow', ...actions];
const honOnly = ['quiet', 'beeper', 'vertical_airflow', 'horizontal_airflow', 'self_clean', 'steri_clean'];

function profileOptions(device, options) {
    return options ?? (device?.ieeeAddr ? store.getValue(device.ieeeAddr, 'ckl_haier_options', {}) : {});
}

function isBasic(device, options) { return profileOptions(device, options).feature_profile !== 'full'; }
function hasRoomTemperature(device, options) {
    const settings = profileOptions(device, options);
    return settings.room_temperature ?? !isBasic(device, settings);
}
function hasClimateEntity(device, options) {
    return !isBasic(device, options) || profileOptions(device, options).climate_entity === true;
}

function modeMask(device, options) {
    return cached(device, 2, 411) & (isBasic(device, options) ? 9 : 411); // basic: off/cool only
}

function cached(device, id, fallback) {
    // ZHC calls exposes() with {isDummyDevice: true} while preparing definitions.
    if (device?.isDummyDevice || typeof device?.getEndpoint !== 'function') return fallback;
    const endpoint = device.getEndpoint(1);
    if (typeof endpoint?.getClusterAttributeValue !== 'function') return fallback;
    return endpoint.getClusterAttributeValue(cluster, id) ?? fallback;
}

function registerCluster(device) {
    device.addCustomCluster(clusterName, {
        name: clusterName,
        ID: cluster,
        attributes: Object.fromEntries(Object.entries(properties).map(([name, [ID, type]]) => [name, {name, ID, type}])),
        commands: {
            poll: {name: 'poll', ID: 0, parameters: []},
            custom_message: {name: 'custom_message', ID: 1, parameters: [{name: 'ack', type: 0x20}, {name: 'frame_type', type: 0x20}, {name: 'data', type: 0x41}]},
        },
        commandsResponse: {},
    });
}

export const extraFrom = {
    cluster: clusterName,
    type: ['attributeReport', 'readResponse'],
    convert: (model, msg, publish, options) => {
        const result = {};
        const basic = isBasic(msg.device, options);
        for (const [key, [id, type, values, scale = 1, unknown]] of Object.entries(properties)) {
            let value = msg.data[key] ?? msg.data[id];
            if (value === undefined || actions.includes(key)) continue;
            if (basic && key !== 'ac_online' && key !== 'swing_mode') continue;
            if (type === 0x29 && value === 0x8000) value = -32768;
            if (unknown !== undefined && value === unknown) value = null;
            else if (values) value = values[value] ?? 'unknown';
            else if (type === 0x10) value = Boolean(value);
            else if (type === 0x41) value = Buffer.from(value).toString('hex');
            else if (type === 0x1f) {
                // herdsman represents a uint64 as [high, low]; keep all bits out of JS Number.
                if (Array.isArray(value)) value = `0x${value.map((v) => v.toString(16).padStart(8, '0')).join('')}`;
                else value = `0x${BigInt(value).toString(16).padStart(16, '0')}`;
            } else if (typeof value === 'number') value = Math.round(value / scale * 10000) / 10000;
            result[key] = value;
        }
        if (basic && ['off', 'vertical', 'horizontal', 'both'].includes(result.swing_mode))
            result.swing_mode = result.swing_mode === 'off' ? 'off' : 'on';
        msg.endpoint?.saveClusterAttributeKeyValue(cluster, msg.data);
        return result;
    },
};

// Before custom-cluster registration, herdsman can still deliver the numeric ID.
export const extraFromUnregistered = {...extraFrom, cluster};

export const extraTo = {
    key: Object.keys(properties),
    convertSet: async (entity, key, value, meta) => {
        if (!writable.includes(key)) throw new Error(`${key} is read-only`);
        const basic = isBasic(meta.device, meta.options);
        if (basic && key !== 'swing_mode') throw new Error(`${key} requires feature_profile: full`);
        if (basic && key === 'swing_mode') {
            if (value !== 'off' && value !== 'on') throw new Error('Basic swing expects off/on');
            if (value === 'on') value = profileOptions(meta.device, meta.options).swing_axis ?? 'vertical';
        }
        const protocol = cached(meta.device, 0, 0);
        const method = cached(meta.device, 5, 0);
        if (method === 2 && key !== 'reset_protocol') throw new Error('AC is in monitor-only mode');
        if (protocol === 1 && honOnly.includes(key)) throw new Error(`${key} requires hOn`);
        if (method === 1 && key === 'steri_clean') throw new Error('Steri-clean requires group control');
        const [id, type, values] = properties[key];
        let raw;
        if (values) {
            raw = Object.keys(values).find((candidate) => values[candidate] === value);
            if (raw === undefined) throw new Error(`Invalid ${key}: ${value}`);
            raw = Number(raw);
        } else {
            if (value !== true && value !== false && value !== 'ON' && value !== 'OFF') throw new Error(`${key} expects true/false`);
            raw = value === true || value === 'ON' ? 1 : 0;
        }
        if (actions.includes(key) && raw !== 1) throw new Error(`${key} is triggered by true only`);
        if (key === 'preset' && (raw === (protocol === 0 ? 4 : 3) || !(cached(meta.device, 4, 31) & (1 << raw))))
            throw new Error(`Unsupported preset: ${value}`);
        if (key === 'swing_mode' && !(cached(meta.device, 3, 15) & (1 << raw))) throw new Error(`Unsupported swing: ${value}`);
        await entity.write(cluster, {[id]: {value: raw, type}});
        // Do not publish requested values as though the AC had confirmed them.
    },
    convertGet: async (entity, key) => entity.read(cluster, [properties[key][0]]),
};

// A split AC has one setpoint, not independent heating/cooling targets.
export const climateTo = {
    key: ['system_mode', 'occupied_heating_setpoint', 'occupied_cooling_setpoint', 'fan_mode'],
    convertSet: async (entity, key, value, meta) => {
        if (cached(meta.device, 5, 0) === 2) throw new Error('AC is in monitor-only mode');
        if (key === 'system_mode') {
            const raw = modes.indexOf(value);
            if (raw < 0 || !(modeMask(meta.device, meta.options) & (1 << raw))) throw new Error(`Unsupported mode: ${value}`);
            await entity.write('hvacThermostat', {systemMode: raw});
        } else if (key === 'fan_mode') {
            if (isBasic(meta.device, meta.options)) throw new Error('Fan control requires feature_profile: full');
            const raw = {off: 0, low: 1, medium: 2, high: 3, auto: 5}[value];
            if (raw === undefined) throw new Error(`Unsupported fan: ${value}`);
            await entity.write('hvacFanCtrl', {fanMode: raw});
        } else {
            const step = cached(meta.device, 0, 0) === 0 && cached(meta.device, 5, 0) === 1 ? 1 : 0.5;
            if (typeof value !== 'number' || !Number.isFinite(value) || value < 16 || value > 30 || value % step !== 0)
                throw new Error(`Setpoint must be 16..30 C in ${step} C steps`);
            const attribute = key === 'occupied_heating_setpoint' ? 'occupiedHeatingSetpoint' : 'occupiedCoolingSetpoint';
            await entity.write('hvacThermostat', {[attribute]: Math.round(value * 100)});
        }
    },
    convertGet: async (entity, key) => {
        if (key === 'fan_mode') await entity.read('hvacFanCtrl', ['fanMode']);
        else await entity.read('hvacThermostat', [key === 'system_mode' ? 'systemMode' :
            key === 'occupied_heating_setpoint' ? 'occupiedHeatingSetpoint' : 'occupiedCoolingSetpoint']);
    },
};

export const powerTo = {
    key: ['ac_power'],
    convertSet: async (entity, key, value, meta) => {
        if (!['ON', 'OFF', true, false].includes(value)) throw new Error('AC power expects ON/OFF');
        // Unlike the read-only `power` measurement in watts, this is an actual control.
        await climateTo.convertSet(entity, 'system_mode', value === 'ON' || value === true ? 'cool' : 'off', meta);
    },
    convertGet: async (entity) => entity.read('hvacThermostat', ['systemMode']),
};

export const advancedTo = {
    key: ['poll', 'custom_message'],
    convertSet: async (entity, key, value, meta) => {
        if (key === 'poll') {
            if (value !== true) throw new Error('Write true to poll');
            await entity.command(cluster, 'poll', {}, {});
        } else {
            if (isBasic(meta.device, meta.options)) throw new Error('Custom messages require feature_profile: full');
            if (cached(meta.device, 5, 0) === 2) throw new Error('AC is in monitor-only mode');
            if (typeof value !== 'string' || !/^[0-9a-f]{2}:[0-9a-f]{0,480}:YES$/i.test(value))
                throw new Error('Custom message format: TYPE_HEX:PAYLOAD_HEX:YES (dangerous; expert use only)');
            const [type, hex, confirm] = value.split(':');
            if (confirm !== 'YES' || hex.length % 2 || Number.parseInt(type, 16) === 0) throw new Error('Invalid custom message');
            await entity.command(cluster, 'custom_message', {ack: 0xa5, frame_type: Number.parseInt(type, 16), data: Buffer.from(hex, 'hex')}, {});
        }
    },
};

export const climateFrom = {
    ...fz.thermostat,
    convert: (...args) => {
        const result = fz.thermostat.convert(...args);
        const [, msg, , options, meta] = args;
        const device = msg.device ?? meta?.device;
        const value = args[1].data.localTemp;
        if (value === -32768 || value === 32768 || !hasRoomTemperature(device, options)) result.local_temperature = null;
        if (!hasRoomTemperature(device, options) && !hasClimateEntity(device, options)) delete result.local_temperature;
        if (modes.includes(result.system_mode) && result.system_mode !== undefined)
            result.ac_power = result.system_mode === 'off' ? 'OFF' : 'ON';
        if (isBasic(device, options)) {
            // Both standard setpoints represent the same AC target; expose a cooling setpoint here.
            if (result.occupied_cooling_setpoint === undefined && result.occupied_heating_setpoint !== undefined)
                result.occupied_cooling_setpoint = result.occupied_heating_setpoint;
            for (const key of Object.keys(result))
                if (!['system_mode', 'occupied_cooling_setpoint', 'local_temperature', 'ac_power'].includes(key)) delete result[key];
        }
        return result;
    },
};

export const fanFrom = {
    ...fz.fan,
    convert: (...args) => isBasic(args[1].device ?? args[4]?.device, args[3]) ? {} : fz.fan.convert(...args),
};

export const definition = {
    zigbeeModel: ['CKL-Haier-Zigbee'],
    model: 'CKL-Haier-Zigbee',
    vendor: 'CKLabs',
    description: 'Haier hOn/SmartAir2 UART to Zigbee adapter',
    version: '0.0.1',
    fromZigbee: [climateFrom, fanFrom, extraFrom, extraFromUnregistered],
    toZigbee: [climateTo, powerTo, extraTo, advancedTo],
    options: [
        e.enum('feature_profile', ea.SET, ['basic', 'full']).withDescription('Default basic: Off/Cool, target temperature and swing. Full enables optional controls and diagnostics.'),
        e.enum('swing_axis', ea.SET, ['vertical', 'horizontal', 'both']).withDescription('Axis used by basic swing ON; default vertical. Select only an axis your AC supports.'),
        e.binary('room_temperature', ea.SET, true, false).withDescription('Use the AC-reported room temperature. Default false in basic, true in full. Not needed to control the AC.'),
        e.binary('climate_entity', ea.SET, true, false).withDescription('Basic profile: use an HA climate card instead of separate mode/target/swing controls. Default false; Z2M climate discovery creates a room-temperature placeholder even if the AC has no sensor.'),
    ],
    onEvent: async (event) => {
        if (event.type === 'stop') { store.clearValue(event.data.ieeeAddr, 'ckl_haier_options'); return; }
        if (event.type === 'start' || event.type === 'deviceOptionsChanged') {
            store.putValue(event.data.device.ieeeAddr, 'ckl_haier_options', event.data.options ?? {});
            if (event.type === 'deviceOptionsChanged') event.data.deviceExposesChanged?.();
        }
        if (event.type === 'start') registerCluster(event.data.device);
    },
    exposes: (device, options) => {
        const protocol = cached(device, 0, 0), method = cached(device, 5, 0);
        const rw = method === 2 ? ea.STATE_GET : ea.ALL;
        const basic = isBasic(device, options);
        const supportedModeMask = modeMask(device, options), swingMask = cached(device, 3, 15), presetMask = cached(device, 4, 31);
        const temperature = hasRoomTemperature(device, options);
        const step = protocol === 0 && method === 1 ? 1 : 0.5;
        const common = [
            e.binary('ac_power', rw, 'ON', 'OFF').withLabel('AC power').withDescription('ON selects Cool and powers on; OFF powers off. Not the power-consumption measurement.'),
            e.binary('ac_online', ea.STATE_GET, true, false).withCategory('diagnostic').withDescription('Recent confirmed AC UART status; false means UART setup/communication needs attention'),
        ];
        if (!hasClimateEntity(device, options)) {
            // Z2M's climate discovery requires room temperature and adds a sensor automatically.
            // Simple controls avoid creating an unknown sensor for genuinely sensorless models.
            return [
                e.enum('system_mode', rw, modes.filter((mode, i) => mode && (supportedModeMask & (1 << i)))).withLabel('AC mode'),
                e.numeric('occupied_cooling_setpoint', rw).withLabel('Target temperature').withUnit('°C')
                    .withValueMin(16).withValueMax(30).withValueStep(step),
                e.enum('swing_mode', rw, ['off', 'on']),
                ...common,
                ...(temperature ? [e.numeric('local_temperature', ea.STATE_GET).withUnit('°C').withLabel('Room temperature')] : []),
            ];
        }
        const climate = e.climate().withSetpoint(basic ? 'occupied_cooling_setpoint' : 'occupied_heating_setpoint',
            16, 30, step, rw)
            // Z2M's HA discovery requires this feature, even when the AC has no room sensor.
            // Keep it null and non-readable rather than inventing a measurement or blocking controls.
            .withLocalTemperature(temperature ? ea.STATE_GET : ea.STATE, temperature ? undefined : 'Not reported by this AC; no effect on power or target temperature')
            .withSystemMode(modes.filter((mode, i) => mode && (supportedModeMask & (1 << i))), rw)
            .withSwingMode(basic ? ['off', 'on'] : properties.swing_mode[2].filter((_, i) => swingMask & (1 << i)), rw);
        const result = [
            climate,
            ...common,
        ];
        if (basic) return result;
        climate.withFanMode(['off', 'low', 'medium', 'high', 'auto'], rw);
        result.push(e.enum('preset', rw, properties.preset[2].filter((_, i) => (presetMask & (1 << i)) && i !== (protocol === 0 ? 4 : 3))));
        for (const key of ['display', 'health', ...(protocol === 0 ? ['quiet', 'beeper'] : [])])
            result.push(e.binary(key, rw, true, false));
        if (protocol === 0) {
            for (const key of ['vertical_airflow', 'horizontal_airflow']) result.push(e.enum(key, rw, Object.values(properties[key][2])));
            for (const [key, unit] of [['humidity', '%'], ['outdoor_temperature', '°C'], ['indoor_coil_temperature', '°C'],
                ['outdoor_coil_temperature', '°C'], ['outdoor_defrost_temperature', '°C'], ['outdoor_in_air_temperature', '°C'],
                ['outdoor_out_air_temperature', '°C'], ['power', 'W'], ['compressor_frequency', 'Hz'], ['compressor_current', 'A'],
                ['expansion_valve_opening', '%'], ['error_code', undefined], ['alarm_count', undefined]]) {
                const expose = e.numeric(key, ea.STATE_GET);
                if (unit) expose.withUnit(unit);
                if (key === 'power') expose.withLabel('Power consumption').withDescription('Measured electrical consumption in watts; not an on/off control');
                result.push(expose);
            }
            for (const key of ['outdoor_fan', 'defrost', 'compressor', 'indoor_fan', 'four_way_valve', 'indoor_electric_heating', 'cleaning_status'])
                result.push(e.enum(key, ea.STATE_GET, properties[key][2]));
            for (const key of ['appliance_name', 'protocol_version', 'software_version', 'hardware_version', 'active_alarms'])
                result.push(e.text(key, ea.STATE_GET));
        }
        if (method !== 2) {
            for (const key of ['power_toggle', ...(protocol === 0 ? ['self_clean', ...(method === 0 ? ['steri_clean'] : [])] : [])])
                result.push(e.binary(key, ea.SET, true, false).withDescription('Write true to trigger; never automatically restored'));
        }
        result.push(e.binary('reset_protocol', ea.SET, true, false));
        result.push(e.binary('poll', ea.SET, true, false));
        if (method !== 2) result.push(e.text('custom_message', ea.SET).withDescription('EXPERT ONLY: TYPE_HEX:PAYLOAD_HEX:YES; arbitrary UART commands may damage appliance settings'));
        for (const key of ['protocol', 'control_method', 'raw_status', 'custom_reply']) result.push(e.text(key, ea.STATE_GET));
        for (const key of ['status_sequence', 'alarm_sequence', 'custom_reply_type', 'custom_reply_sequence']) result.push(e.numeric(key, ea.STATE_GET));
        return result;
    },
    configure: async (device, coordinatorEndpoint) => {
        registerCluster(device);
        const endpoint = device.getEndpoint(1);
        const basic = isBasic(device);
        const temperature = hasRoomTemperature(device);
        await reporting.bind(endpoint, coordinatorEndpoint, ['hvacThermostat', ...(!basic ? ['hvacFanCtrl'] : []), cluster]);
        endpoint.saveClusterAttributeKeyValue(cluster, await endpoint.read(cluster, [0, 1, 2, 3, 4, 5]));
        if (temperature) await reporting.thermostatTemperature(endpoint);
        await reporting.thermostatSystemMode(endpoint);
        await reporting.thermostatOccupiedCoolingSetpoint(endpoint);
        if (!basic) {
            await reporting.thermostatOccupiedHeatingSetpoint(endpoint);
            await reporting.fanMode(endpoint);
        }
        // Configure reporting does not guarantee an immediate report for unchanged values.
        // Read mode/target now so HA's power control and setpoint do not remain empty.
        await endpoint.read('hvacThermostat', ['systemMode', 'occupiedCoolingSetpoint', ...(!basic ? ['occupiedHeatingSetpoint'] : [])]);
        if (temperature) await endpoint.read('hvacThermostat', ['localTemp']);
        if (!basic) await endpoint.read('hvacFanCtrl', ['fanMode']);
        const protocol = cached(device, 0, 0);
        const ids = Object.entries(properties).filter(([key]) => (!basic || ['ac_online', 'swing_mode'].includes(key)) && !actions.includes(key) && key !== 'raw_status' &&
            key !== 'status_sequence' && key !== 'custom_reply' && (protocol === 0 || !honOnly.includes(key)) &&
            !(protocol === 1 && properties[key][0] >= 0x18 && properties[key][0] <= 0x52)).map(([, [ID, type]]) => ({ID, type}));
        // Keep frames small; raw status is deliberately opt-in (GET only by default).
        for (let i = 0; i < ids.length; i += 4) {
            await endpoint.configureReporting(cluster, ids.slice(i, i + 4).map((attribute) => ({
                attribute, minimumReportInterval: 1, maximumReportInterval: 300, reportableChange: 1,
            })));
            await endpoint.read(cluster, ids.slice(i, i + 4).map(({ID}) => ID));
        }
        // Capability changes affect dynamic exposes after a reconfigure/re-interview.
    },
};

export default definition;

const assert = require('node:assert/strict');
const fs = require('node:fs/promises');
const path = require('node:path');
const {test} = require('node:test');
const {appendFirmwareNotes, publish} = require('../tools/publish_release.cjs');

const notes = '<!-- firmware-assets:start -->\nNew firmware table\n<!-- firmware-assets:end -->\n';
const oldNotes = notes.replace('New firmware table', 'Old firmware table');

test('appends without changing hand-written notes', () => {
    assert.equal(appendFirmwareNotes('Human release notes', notes), `Human release notes\n\n${notes}`);
    assert.equal(appendFirmwareNotes(null, notes), notes);
});

test('reruns replace only the managed block and do not duplicate it', () => {
    const body = `Human introduction\n\n${oldNotes}\nHuman footer\n`;
    const expected = body.replace('Old firmware table', 'New firmware table');
    assert.equal(appendFirmwareNotes(body, notes), expected);
    assert.equal(appendFirmwareNotes(expected, notes), expected);
});

test('refuses malformed or duplicate managed sections', () => {
    for (const body of ['<!-- firmware-assets:start -->', '<!-- firmware-assets:end -->',
        '<!-- firmware-assets:end --><!-- firmware-assets:start -->', notes + oldNotes]) {
        assert.throws(() => appendFirmwareNotes(body, notes), /Malformed managed/);
    }
});

async function fixture(t, {existing = true, draft = false, body = 'Human release notes',
    tag = 'v0.1.0', uploadError = false, getError} = {}) {
    const scratch = path.join(__dirname, '..', 'build-release-tests');
    await fs.mkdir(scratch, {recursive: true});
    const directory = await fs.mkdtemp(path.join(scratch, 'publish-'));
    t.after(() => fs.rm(directory, {recursive: true, force: true}));
    const assetsDir = path.join(directory, 'assets');
    const notesFile = path.join(directory, 'notes.md');
    await fs.mkdir(assetsDir);
    await fs.writeFile(path.join(assetsDir, 'firmware.bin'), 'firmware');
    await fs.writeFile(path.join(assetsDir, 'firmware.bin.sha256'), 'checksum');
    await fs.writeFile(notesFile, notes);
    const calls = [];
    let state = {id: 42, body, draft, tag_name: tag};
    const repos = {};
    for (const name of ['getReleaseByTag', 'generateReleaseNotes', 'createRelease',
        'listReleases', 'listReleaseAssets', 'deleteReleaseAsset', 'uploadReleaseAsset', 'getRelease', 'updateRelease']) {
        repos[name] = async args => {
            calls.push({name, args});
            if (name === 'getReleaseByTag') {
                if (getError) throw getError;
                if (!existing || draft) throw Object.assign(new Error('Not found'), {status: 404});
            }
            if (name === 'generateReleaseNotes') return {data: {body: 'Generated changes'}};
            if (name === 'createRelease' || name === 'updateRelease') state = {...state, ...args};
            if (name === 'getRelease') state = {...state, body: state.body + '\nHuman edit during upload'};
            if (name === 'uploadReleaseAsset' && uploadError) throw new Error('Upload failed');
            return {data: {...state}};
        };
    }
    const github = {
        rest: {repos},
        paginate: async (method, args) => {
            if (method === repos.listReleases) return existing ? [state] : [];
            assert.equal(method, repos.listReleaseAssets);
            assert.equal(args.release_id, 42);
            return [{id: 7, name: 'firmware.bin'}, {id: 8, name: 'unrelated-user-asset.txt'}];
        },
    };
    return {calls, run: () => publish({github, context: {repo: {owner: 'example', repo: 'haier-zigbee'}},
        assetsDir, notesFile, tag})};
}

test('updates an existing release, clobbers matching assets only, and preserves human notes', async t => {
    const {calls, run} = await fixture(t);
    await run();
    assert.equal(calls.some(call => call.name === 'createRelease'), false);
    assert.deepEqual(calls.filter(call => call.name === 'deleteReleaseAsset').map(call => call.args.asset_id), [7]);
    const uploads = calls.filter(call => call.name === 'uploadReleaseAsset');
    assert.deepEqual(uploads.map(call => call.args.name), ['firmware.bin', 'firmware.bin.sha256']);
    assert.equal(uploads[0].args.data.toString(), 'firmware');
    const update = calls.find(call => call.name === 'updateRelease').args;
    assert.equal(update.body, `Human release notes\nHuman edit during upload\n\n${notes}`);
    assert.equal('draft' in update, false);
    assert.equal('prerelease' in update, false);
    assert.equal('name' in update, false);
});

test('creates a draft, uploads assets, then publishes with generated changes retained', async t => {
    const {calls, run} = await fixture(t, {existing: false});
    await run();
    const create = calls.find(call => call.name === 'createRelease').args;
    assert.equal(create.draft, true);
    assert.equal(create.prerelease, true);
    const update = calls.at(-1);
    assert.equal(update.name, 'updateRelease');
    assert.equal(update.args.draft, false);
    assert.match(update.args.body, /Generated changes/);
    assert.match(update.args.body, /Human edit during upload/);
    assert.equal(update.args.body.includes('firmware-release:pending'), false);
    assert.equal(update.args.body.split('New firmware table').length, 2);
});

test('classifies stable and semver pre-release tags', async t => {
    for (const [tag, prerelease] of [['v1.2.3', false], ['v1.2.3-rc.1', true]]) {
        const {calls, run} = await fixture(t, {existing: false, tag});
        await run();
        assert.equal(calls.find(call => call.name === 'createRelease').args.prerelease, prerelease);
    }
});

test('does not publish an existing human-created draft', async t => {
    const {calls, run} = await fixture(t, {draft: true});
    await run();
    assert.equal('draft' in calls.find(call => call.name === 'updateRelease').args, false);
});

test('reruns finish a managed draft left by an interrupted upload', async t => {
    const {calls, run} = await fixture(t, {
        draft: true, body: `Generated changes\n${oldNotes}\n<!-- firmware-release:pending -->`,
    });
    await run();
    const update = calls.find(call => call.name === 'updateRelease').args;
    assert.equal(update.draft, false);
    assert.equal(update.body.includes('firmware-release:pending'), false);
    assert.equal(update.body.includes('Old firmware table'), false);
});

test('upload failures never publish a partial new release', async t => {
    const {calls, run} = await fixture(t, {existing: false, uploadError: true});
    await assert.rejects(run, /Upload failed/);
    assert.equal(calls.some(call => call.name === 'updateRelease'), false);
});

test('API failures other than 404 never create a release', async t => {
    const {calls, run} = await fixture(t, {getError: Object.assign(new Error('Forbidden'), {status: 403})});
    await assert.rejects(run, /Forbidden/);
    assert.equal(calls.some(call => call.name === 'createRelease'), false);
});

// Called by actions/github-script after all firmware assets have been validated.
const fs = require('node:fs/promises');
const path = require('node:path');

const START = '<!-- firmware-assets:start -->';
const END = '<!-- firmware-assets:end -->';
const PENDING = '<!-- firmware-release:pending -->';

function appendFirmwareNotes(body, notes) {
    body = body || '';
    const start = body.indexOf(START);
    const end = body.indexOf(END);
    if (start === -1 && end === -1) {
        return `${body}${body ? '\n\n' : ''}${notes.trim()}\n`;
    }
    if (start === -1 || end < start || body.indexOf(START, start + START.length) !== -1 ||
        body.indexOf(END, end + END.length) !== -1) {
        throw new Error('Malformed managed firmware section; refusing to overwrite release notes');
    }
    return body.slice(0, start) + notes.trim() + body.slice(end + END.length);
}

async function publish({github, context, assetsDir, notesFile, tag}) {
    const repo = {owner: context.repo.owner, repo: context.repo.repo};
    const notes = await fs.readFile(notesFile, 'utf8');
    let release;
    try {
        release = (await github.rest.repos.getReleaseByTag({...repo, tag})).data;
    } catch (error) {
        if (error.status !== 404) throw error;
        // The by-tag endpoint only promises published releases; also find drafts.
        const releases = await github.paginate(github.rest.repos.listReleases, {...repo, per_page: 100});
        release = releases.find(candidate => candidate.tag_name === tag);
        if (!release) {
            const generated = await github.rest.repos.generateReleaseNotes({...repo, tag_name: tag});
            release = (await github.rest.repos.createRelease({
                ...repo, tag_name: tag, name: tag,
                body: `${appendFirmwareNotes(generated.data.body, notes)}\n${PENDING}`,
                draft: true, prerelease: tag.startsWith('v0.') || tag.includes('-'),
            })).data;
        }
    }
    // Check markers before touching an existing release's assets.
    appendFirmwareNotes(release.body, notes);
    const assets = await github.paginate(github.rest.repos.listReleaseAssets, {
        ...repo, release_id: release.id, per_page: 100,
    });
    for (const name of (await fs.readdir(assetsDir)).sort()) {
        const existing = assets.find(asset => asset.name === name);
        if (existing) await github.rest.repos.deleteReleaseAsset({...repo, asset_id: existing.id});
        await github.rest.repos.uploadReleaseAsset({
            ...repo, release_id: release.id, name,
            data: await fs.readFile(path.join(assetsDir, name)),
            headers: {'content-type': name.endsWith('.zip') ? 'application/zip' :
                name.endsWith('.bin') ? 'application/octet-stream' : 'text/plain'},
        });
    }
    // Re-read to preserve any human edits made while the assets were uploading.
    const current = (await github.rest.repos.getRelease({...repo, release_id: release.id})).data;
    const managedDraft = current.draft && (current.body || '').includes(PENDING);
    await github.rest.repos.updateRelease({
        ...repo, release_id: release.id,
        body: appendFirmwareNotes(current.body, notes).replace(PENDING, ''),
        // The marker lets reruns finish publishing a draft after an interrupted upload.
        // Never publish unrelated drafts or change an existing release's other metadata.
        ...(managedDraft ? {draft: false} : {}),
    });
}

module.exports = {appendFirmwareNotes, publish};

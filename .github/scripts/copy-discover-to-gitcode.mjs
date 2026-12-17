#!/usr/bin/env node
/**
 * Copy discover.json to the default branch of the GitCode mirror, byte for byte.
 *
 *   node .github/scripts/copy-discover-to-gitcode.mjs --from <file> --commit <sha>
 *
 * A version of AnimeLogon without Steam shows on its Discover page what discover.json at the root
 * of this repository's master branch says (app/src/updates.h). It reads the file from GitHub, and
 * for people GitHub is slow or closed to, from the default branch of
 * https://gitcode.com/nominaawa/AnimeLogon: at raw.gitcode.com, and through GitCode's contents API
 * when that gives nothing. The settings window in Chinese asks GitCode first. This puts the same bytes
 * there.
 *
 * `--from` is the file as git stores it (git cat-file, not the checkout, whose line endings follow
 * .gitattributes), so that GitCode serves what raw.githubusercontent.com serves. `--commit` is the
 * commit it was read from, named in the commit made on GitCode.
 *
 * A file the settings app would not read (not JSON, no format number) is not copied: the run fails
 * instead, and GitCode keeps the last copy that was readable. A copy already the same is left alone,
 * so the nightly run that checks it changes nothing.
 *
 * GitCode's contents API (Gitee's v5): GET answers anonymously with the file's base64 content and
 * blob sha, POST creates the file and PUT replaces it given that sha. After a change the file is read
 * back as the settings app reads it, without the token. The API counts everybody without a token as one
 * and refuses them all (429) once they have asked too often in an hour.
 *
 * The token comes from GITCODE_TOKEN (read/write on Repository). It is sent only to api.gitcode.com
 * and never printed.
 */
import fs from "node:fs";

const OWNER = "nominaawa";
const REPO = "AnimeLogon";
const API = process.env.GITCODE_API_URL || "https://api.gitcode.com/api/v5";
const RAW = process.env.GITCODE_RAW_URL || "https://raw.gitcode.com";
const SOURCE = "https://github.com/helloyork/AnimeLogon";
/** The branch the mirror was created with, which the settings app asks for. */
const BRANCH = "main";
const FILE = "discover.json";
/** How long GitCode may go on giving people who are not signed in the copy before this one. */
const ANYONE_WAIT_MS = 8 * 60_000;
const ANYONE_EVERY_MS = 20_000;

function parseArgs(argv) {
    const args = {};
    for (let index = 0; index < argv.length; index += 1) {
        const key = argv[index];
        if (!key.startsWith("--")) {
            throw new Error(`Unexpected argument ${key}`);
        }
        args[key.slice(2)] = argv[index + 1];
        index += 1;
    }
    return args;
}

/** Whether `bytes` is a discover.json the settings app reads: a JSON object with a format number. */
function readable(bytes) {
    let text = bytes.toString("utf8");
    if (text.charCodeAt(0) === 0xfeff) {
        text = text.slice(1);
    }
    try {
        const value = JSON.parse(text);
        return value !== null && typeof value === "object" && !Array.isArray(value) &&
            typeof value.format === "number" && value.format >= 1;
    } catch {
        return false;
    }
}

/** Calls GitCode's API with `token`, or as anyone when it is null. */
function api(token) {
    return async (method, route, body) => {
        const response = await fetch(`${API}${route}`, {
            method,
            headers: {
                ...(token ? { Authorization: `Bearer ${token}` } : {}),
                ...(body ? { "Content-Type": "application/json; charset=utf-8" } : {}),
            },
            body: body ? JSON.stringify(body) : undefined,
            signal: AbortSignal.timeout(60_000),
        });
        const text = await response.text();
        let json = null;
        try {
            json = text ? JSON.parse(text) : null;
        } catch {
            // Reported with the status by the caller.
        }
        return { status: response.status, json, text };
    };
}

/** The file on GitCode's branch: { bytes, sha }, or null when it is not there. */
async function onGitCode(call) {
    const route = `/repos/${OWNER}/${REPO}/contents/${FILE}?ref=${BRANCH}`;
    const answer = await call("GET", route);
    if (answer.status === 404) {
        return null;
    }
    if (answer.status !== 200 || !answer.json || answer.json.type !== "file" || typeof answer.json.sha !== "string") {
        throw new Error(`GitCode answered ${answer.status} for ${FILE}: ${answer.text.slice(0, 300)}`);
    }
    const content = typeof answer.json.content === "string" ? answer.json.content : "";
    return { bytes: Buffer.from(content, "base64"), sha: answer.json.sha };
}

/** The file as the settings app reads it, without a token: from each address in turn, { address, bytes }. */
async function* forAnyone() {
    const raw = `${RAW}/${OWNER}/${REPO}/raw/${BRANCH}/${FILE}`;
    try {
        const response = await fetch(raw, { signal: AbortSignal.timeout(60_000) });
        if (response.status === 200) {
            yield { address: raw, bytes: Buffer.from(await response.arrayBuffer()) };
        }
    } catch {
        // The API is asked next.
    }
    try {
        const there = await onGitCode(api(null));
        if (there) {
            yield { address: `${API}/repos/${OWNER}/${REPO}/contents/${FILE}?ref=${BRANCH}`, bytes: there.bytes };
        }
    } catch {
        // Nothing from it this time.
    }
}

async function main() {
    const args = parseArgs(process.argv.slice(2));
    if (!args.from) {
        throw new Error("Usage: copy-discover-to-gitcode.mjs --from <file> --commit <sha>");
    }
    const token = (process.env.GITCODE_TOKEN || "").trim();
    if (!token) {
        throw new Error("No GitCode token: set GITCODE_TOKEN.");
    }
    const bytes = fs.readFileSync(args.from);
    if (!readable(bytes)) {
        throw new Error(`${FILE} is not one the settings app reads (a JSON object with a "format" number), so it was not copied. GitCode keeps the last copy.`);
    }
    const call = api(token);
    const there = await onGitCode(call);
    if (there && there.bytes.equals(bytes)) {
        console.log(`GitCode already has this ${FILE} (${bytes.length} bytes).`);
        return;
    }

    const from = args.commit ? `${SOURCE}/blob/${args.commit}/${FILE}` : SOURCE;
    const body = { content: bytes.toString("base64"), message: `Copy ${FILE} from ${from}`, branch: BRANCH };
    const route = `/repos/${OWNER}/${REPO}/contents/${FILE}`;
    const answer = there ? await call("PUT", route, { ...body, sha: there.sha }) : await call("POST", route, body);
    if (answer.status !== 200 && answer.status !== 201) {
        throw new Error(`GitCode answered ${answer.status} when ${there ? "replacing" : "creating"} ${FILE}: ${answer.text.slice(0, 300)}`);
    }
    console.log(`${there ? "Replaced" : "Created"} ${FILE} on GitCode (${bytes.length} bytes, commit ${answer.json?.commit?.sha ?? "?"}).`);

    const now = await onGitCode(call);
    if (!now || !now.bytes.equals(bytes)) {
        throw new Error(`GitCode's API does not give back the ${FILE} just written.`);
    }
    const until = Date.now() + ANYONE_WAIT_MS;
    for (;;) {
        let other = null;
        for await (const served of forAnyone()) {
            if (served.bytes.equals(bytes)) {
                console.log(`GitCode gives it to anyone at ${served.address}.`);
                return;
            }
            other = served;
        }
        if (Date.now() >= until) {
            throw new Error(`GitCode still gives anyone ${other ? `another ${FILE} (${other.bytes.length} bytes, ${other.address})` : "nothing"} after ${ANYONE_WAIT_MS / 60_000} minutes.`);
        }
        await new Promise(resolve => setTimeout(resolve, ANYONE_EVERY_MS));
    }
}

main().catch(error => {
    console.error(error.message);
    process.exitCode = 1;
});

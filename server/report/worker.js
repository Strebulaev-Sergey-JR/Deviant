// Takes a player's report from the app and files it as an issue, so that the player needs no account.
// The token that may write issues stays here and never ships in the app.
//
// A picture or video comes first, one to a request at /file, and is kept as a file of a release in the
// same private repository, a release for each month. The report then names the files it goes with.
//
// Setting up, once:
//   1. Make the repository named in wrangler.toml, private: the app tells players that only the
//      developers see a report. It needs one commit, a README for one: an empty one takes no release.
//   2. Make a fine-grained token for that repository alone, with "Issues: read and write" and
//      "Contents: read and write", which releases and their files need.
//   3. npx wrangler secret put GITHUB_TOKEN && npx wrangler deploy
//   4. Put the printed address into report_address in app/src/main/res/values/strings.xml.

const LIMIT = 80_000; // bytes of one report
const FILE_LIMIT = 50 * 1024 * 1024; // bytes of one picture or video, the same as in the app
const FILES = 4; // to one report, the same as in the app
const KINDS = {
  'image/jpeg': 'jpg',
  'image/png': 'png',
  'image/webp': 'webp',
  'image/gif': 'gif',
  'image/heic': 'heic',
  'image/heif': 'heif',
  'video/mp4': 'mp4',
  'video/webm': 'webm',
  'video/3gpp': '3gp',
  'video/quicktime': 'mov',
  'video/x-matroska': 'mkv',
  // What the app measured while a game ran.
  'application/gzip': 'gz',
};
// Only names that were made here are ever linked.
const STORED = new RegExp(`^attachments-\\d{4}-\\d{2}/[0-9a-f-]{36}\\.(${Object.values(KINDS).join('|')})$`);

export default {
  async fetch(request, env) {
    if (request.method !== 'POST') return answer(405);
    const from = request.headers.get('CF-Connecting-IP') ?? '';
    if (new URL(request.url).pathname === '/file') return keep(request, env, from);
    if (!(await env.REPORTS.limit({ key: from })).success) return answer(429);
    // The declared length is not to be trusted, so the body itself is measured.
    const body = await request.arrayBuffer();
    if (body.byteLength > LIMIT) return answer(413);
    let sent;
    try {
      sent = JSON.parse(new TextDecoder().decode(body));
    } catch {
      return answer(400);
    }
    const { title, message, report } = sent ?? {};
    if (![title, message, report].every((part) => typeof part === 'string') || !report) return answer(400);
    const files = sent.files ?? [];
    // One more than the player may attach: the app's file of measurements.
    if (!Array.isArray(files) || files.length > FILES + 1) return answer(400);
    if (!files.every((file) => typeof file === 'string' && STORED.test(file))) return answer(400);
    const links = files.map((file) => `- https://github.com/${env.REPO}/releases/download/${file}`);

    const filed = await github(env, `https://api.github.com/repos/${env.REPO}/issues`, {
      method: 'POST',
      body: JSON.stringify({
        title: title.replace(/[\s@]+/g, ' ').trim().slice(0, 100) || 'Report',
        // GitHub takes at most 65536 characters.
        body: [fenced(message.slice(0, 4000) || '(no message)'), ...links, fenced(report.slice(0, 55_000))].join('\n\n'),
      }),
    });
    if (filed.status !== 201) {
      console.log('GitHub answered', filed.status, await filed.text());
      return answer(502);
    }
    return Response.json({ number: (await filed.json()).number }, { status: 201 });
  },
};

async function keep(request, env, from) {
  // Counted apart from the reports: one report comes with several files.
  if (!(await env.FILES.limit({ key: from })).success) return answer(429);
  const type = request.headers.get('Content-Type') ?? '';
  if (!Object.hasOwn(KINDS, type)) return answer(415);
  const length = Number(request.headers.get('Content-Length'));
  if (!Number.isInteger(length) || length <= 0 || !request.body) return answer(411);
  if (length > FILE_LIMIT) return answer(413);
  // A release holds at most a thousand files, which also bounds what can be poured in within a month.
  const tag = `attachments-${new Date().toISOString().slice(0, 7)}`;
  const release = await releaseOf(env, tag);
  if (!release) return answer(502);
  const name = `${crypto.randomUUID()}.${KINDS[type]}`;
  // Passed on as it arrives, and cut off if it is not as long as it was said to be.
  const stored = await github(env, `https://uploads.github.com/repos/${env.REPO}/releases/${release}/assets?name=${name}`, {
    method: 'POST',
    headers: { 'Content-Type': type },
    body: request.body.pipeThrough(new FixedLengthStream(length)),
  });
  if (stored.status !== 201) {
    console.log('GitHub answered', stored.status, await stored.text());
    return answer(502);
  }
  return Response.json({ file: `${tag}/${name}` }, { status: 201 });
}

/** The number of the release of that tag, which is made when there is none; nothing if it cannot be. */
async function releaseOf(env, tag) {
  const releases = `https://api.github.com/repos/${env.REPO}/releases`;
  let found = await github(env, `${releases}/tags/${tag}`);
  if (found.status === 404) {
    found = await github(env, releases, { method: 'POST', body: JSON.stringify({ tag_name: tag, name: tag }) });
    // Another upload may have made it just now.
    if (found.status === 422) found = await github(env, `${releases}/tags/${tag}`);
  }
  if (!found.ok) {
    console.log('GitHub answered', found.status, await found.text());
    return null;
  }
  return (await found.json()).id;
}

const github = (env, url, options = {}) =>
  fetch(url, {
    ...options,
    headers: {
      Authorization: `Bearer ${env.GITHUB_TOKEN}`,
      Accept: 'application/vnd.github+json',
      'User-Agent': 'deviant-report',
      ...options.headers,
    },
  });

const answer = (status) => new Response(null, { status });

// As written by the player: nothing in it mentions anybody or draws anything.
function fenced(text) {
  const longest = Math.max(2, ...(text.match(/`+/g) ?? []).map((run) => run.length));
  const fence = '`'.repeat(longest + 1);
  return `${fence}text\n${text}\n${fence}`;
}

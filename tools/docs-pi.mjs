// Pi extension for tools/generate-docs.
import { execFile } from 'node:child_process';
import { mkdir, mkdtemp, rm, writeFile } from 'node:fs/promises';
import { tmpdir } from 'node:os';
import path from 'node:path';
import { fileURLToPath } from 'node:url';

const root = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '..');
const LIMIT = 8000;

export default function docsPi(pi) {
  // Pin normal service for OpenAI without changing other providers' payloads.
  pi.on('before_provider_request', (event, ctx) => {
    if (['openai-responses', 'openai-codex-responses'].includes(ctx.model?.api)) {
      return { ...event.payload, service_tier: 'default' };
    }
  });

  // Let the writer check its examples. Each run gets a fresh temporary
  // directory as its working directory, so files the code creates stay out
  // of the repository.
  pi.registerTool({
    name: 'run_otium',
    label: 'Run Otium',
    description: 'Run an Otium program with ./otium and return its output and exit status. ' +
      'The program is saved as example.ot in an empty directory. Pass files to put more files ' +
      'beside it, and args to replace the command line, such as ["lint", "example.ot"] or ' +
      '["-L", "src", "example.ot"].',
    promptSnippet: 'Run Otium code to check that an example works',
    promptGuidelines: [
      'Use run_otium to check every code example before putting it in the document. ' +
        'Print results with write or println and compare them with the comments you show.',
    ],
    parameters: {
      type: 'object',
      properties: {
        code: { type: 'string', description: 'Otium source to run as a program' },
        files: {
          type: 'object',
          additionalProperties: { type: 'string' },
          description: 'More files to write first: relative path to contents',
        },
        args: {
          type: 'array',
          items: { type: 'string' },
          description: 'Arguments for ./otium (default: ["example.ot"])',
        },
      },
      required: ['code'],
    },
    async execute(_id, params, signal) {
      const dir = await mkdtemp(path.join(tmpdir(), 'otium-docs-'));
      try {
        const files = { ...params.files, 'example.ot': params.code };
        for (const [name, text] of Object.entries(files)) {
          const file = path.resolve(dir, name);
          if (!file.startsWith(dir + path.sep)) throw new Error(`${name} is outside the directory`);
          await mkdir(path.dirname(file), { recursive: true });
          await writeFile(file, text);
        }
        const { code, output } = await new Promise((resolve) => {
          execFile(path.join(root, 'otium'), params.args ?? ['example.ot'], { cwd: dir, timeout: 20000, signal },
            (error, stdout, stderr) => resolve({
              code: error ? (error.killed ? 'timeout' : error.code ?? 1) : 0,
              output: stdout + stderr,
            }));
        });
        const text = output.length > LIMIT ? output.slice(0, LIMIT) + '\n[output truncated]' : output;
        return { content: [{ type: 'text', text: `exit: ${code}\n${text}` }], details: {} };
      } finally {
        await rm(dir, { recursive: true, force: true });
      }
    },
  });
}

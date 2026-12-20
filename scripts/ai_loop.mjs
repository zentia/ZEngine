#!/usr/bin/env node
/** 设备侧 AI 编排闭环：校验工程文本 + 触发云端 CI，输出状态 JSON。
 *
 *  只依赖 Node 22（workbuddy-android 的 proot 自带），不依赖 Blender /
 *  RenderDoc / NDK / Python —— 手机上可以直接跑。用法见 doc/AI_GAME_ENGINE_LOOP.md。
 *
 *    node scripts/ai_loop.mjs                 # 校验 spec / TS
 *    node scripts/ai_loop.mjs --trigger       # 校验后触发 workflow_dispatch
 */
import fs from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';

export const REPO_ROOT = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '..');
const DEFAULT_WORKFLOW = process.env.ZENGINE_WORKFLOW || 'build_device_artifact.yml';
const DEFAULT_REPO = process.env.ZENGINE_REPO || 'zentia/zengine';

/** 只做文本校验：spec JSON 可解析、TS 脚本目录可读 */
export function validateProject(root = REPO_ROOT) {
  const result = { status: 'ok', specs: [], scripts: [], errors: [] };
  const specDir = path.join(root, 'projects/WanderingBlade/art/spec');
  try {
    for (const f of fs.readdirSync(specDir).filter((x) => x.endsWith('.json')).sort()) {
      const p = path.join(specDir, f);
      try {
        JSON.parse(fs.readFileSync(p, 'utf8'));
        result.specs.push(f);
      } catch (e) {
        result.errors.push(`${f}: ${e.message}`);
      }
    }
  } catch (e) {
    result.errors.push(`spec 目录不可读: ${e.message}`);
  }
  const scriptsDir = path.join(root, 'projects/WanderingBlade/Scripts');
  try {
    if (fs.existsSync(scriptsDir)) {
      result.scripts = fs.readdirSync(scriptsDir).filter((x) => x.endsWith('.ts'));
    }
  } catch (e) {
    result.errors.push(`Scripts 目录不可读: ${e.message}`);
  }
  if (result.errors.length) result.status = 'failed';
  return result;
}

function readToken(root = REPO_ROOT) {
  if (process.env.GITHUB_TOKEN) return process.env.GITHUB_TOKEN;
  for (const p of [path.join(root, '.github-token'), '/sdcard/Download/.github-token']) {
    try {
      const t = fs.readFileSync(p, 'utf8').trim();
      if (t) return t;
    } catch { /* 没有就继续 */ }
  }
  return null;
}

/** 触发云端构建；token 只从环境或 persist/workspace 下的文件读，不写进仓库、不出现在输出里 */
export async function triggerBuild({
  repo = DEFAULT_REPO,
  workflow = DEFAULT_WORKFLOW,
  ref = 'main',
  root = REPO_ROOT,
} = {}) {
  const token = readToken(root);
  if (!token) {
    return { status: 'failed', error: 'GITHUB_TOKEN 未配置（环境变量或 /root/workspace/.github-token）' };
  }
  try {
    const r = await fetch(`https://api.github.com/repos/${repo}/actions/workflows/${workflow}/dispatches`, {
      method: 'POST',
      headers: {
        Authorization: `Bearer ${token}`,
        Accept: 'application/vnd.github+json',
        'X-GitHub-Api-Version': '2022-11-28',
        'Content-Type': 'application/json',
      },
      body: JSON.stringify({ ref }),
      signal: AbortSignal.timeout(15000),
    });
    if (r.status !== 204) {
      return { status: 'failed', http: r.status, error: (await r.text()).slice(0, 300) };
    }
    return { status: 'ok', dispatched: true, repo, workflow, ref };
  } catch (e) {
    return { status: 'failed', error: String(e) };
  }
}

function main() {
  const args = process.argv.slice(2);
  const has = (n) => args.includes(n);
  const get = (n, d) => { const i = args.indexOf(n); return i >= 0 ? args[i + 1] : d; };
  (async () => {
    const out = { status: 'ok', steps: [] };
    if (!has('--trigger-only')) {
      out.validate = validateProject(get('--repo-root', REPO_ROOT));
      out.steps.push('validate');
      if (out.validate.status === 'failed') {
        out.status = 'failed';
        console.log(JSON.stringify(out, null, 2));
        process.exit(1);
      }
    }
    if (has('--trigger')) {
      out.trigger = await triggerBuild({
        repo: get('--repo', DEFAULT_REPO),
        workflow: get('--workflow', DEFAULT_WORKFLOW),
        ref: get('--ref', 'main'),
      });
      out.steps.push('trigger');
      if (out.trigger.status !== 'ok') out.status = 'failed';
    }
    console.log(JSON.stringify(out, null, 2));
    if (out.status !== 'ok') process.exit(1);
  })();
}

if (process.argv[1] && path.resolve(process.argv[1]) === path.resolve(fileURLToPath(import.meta.url))) main();

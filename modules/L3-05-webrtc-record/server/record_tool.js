#!/usr/bin/env node
'use strict';

/*
 * L3-05 WebRTC 音视频录制与转码 —— 服务端录制产物处理工具
 *
 * 定位：浏览器端 MediaRecorder 产出的通常是 WebM（VP8/VP9 + Opus）。本机无法跑浏览器，
 *       因此本工具聚焦"服务端录制产物的转码/修复/校验"这一可测链路：
 *       用 ffmpeg 合成等价的 WebM 录制产物，再做转封装/转码与完整性校验。
 *
 * 子命令：
 *   make-webm <out.webm> [seconds]   用 ffmpeg 合成带音视频的 WebM（VP9 + Opus），模拟录制产物
 *   transcode <in.webm> <out.mp4>    转封装/转码为 mp4 并加 -movflags +faststart
 *   verify <file>                    用 ffprobe 打印 Streams/Video/Audio/Duration
 *
 * ffmpeg 路径来源：命令行全局参数 --ffmpeg <path>，或环境变量 AV_FFMPEG，缺省尝试 ffmpeg。
 * ffprobe 路径：优先与 ffmpeg 同目录的 ffprobe，否则回退 PATH 上的 ffprobe（可用 AV_FFPROBE 覆盖）。
 *
 * 退出码：0 成功；1 参数/文件错误；2 ffmpeg/ffprobe 执行失败。
 */

const { spawnSync } = require('node:child_process');
const fs = require('node:fs');
const path = require('node:path');

function resolveFfprobe(ffmpeg) {
  if (process.env.AV_FFPROBE) return process.env.AV_FFPROBE;
  const dir = path.dirname(ffmpeg);
  if (dir && dir !== '.' && dir !== '') {
    const name = process.platform === 'win32' ? 'ffprobe.exe' : 'ffprobe';
    const cand = path.join(dir, name);
    if (fs.existsSync(cand)) return cand;
  }
  return 'ffprobe';
}

// 解析全局参数：--ffmpeg <path> 可置于子命令之前；返回 { ffmpeg, rest }
function parseGlobal(argv) {
  let ffmpeg = process.env.AV_FFMPEG || 'ffmpeg';
  const rest = [];
  for (let i = 0; i < argv.length; i++) {
    const a = argv[i];
    if (a === '--ffmpeg' && i + 1 < argv.length) {
      ffmpeg = argv[++i];
    } else if (a.startsWith('--ffmpeg=')) {
      ffmpeg = a.slice('--ffmpeg='.length);
    } else {
      rest.push(a);
    }
  }
  return { ffmpeg, rest };
}

function run(exe, args) {
  const r = spawnSync(exe, args, { encoding: 'utf8', maxBuffer: 256 * 1024 * 1024 });
  const out = `${r.stdout || ''}${r.stderr || ''}`;
  if (r.error) {
    return { code: 2, out: `${out}${r.error.message}`, missing: r.error.code === 'ENOENT' };
  }
  return { code: r.status === null ? 2 : r.status, out, missing: false };
}

function die(msg, code) {
  process.stderr.write(`ERROR: ${msg}\n`);
  process.exit(code);
}

function requirePositiveNumber(s, fallback) {
  if (s === undefined) return fallback;
  const n = Number(s);
  if (!Number.isFinite(n) || n <= 0) return null;
  return n;
}

// ---------- 子命令 ----------

// 合成一段等价于 MediaRecorder 产物的 WebM：VP9 视频 + Opus 音频
function cmdMakeWebm(ffmpeg, args) {
  const out = args[0];
  if (!out) die('usage: make-webm <out.webm> [seconds]', 1);
  const seconds = requirePositiveNumber(args[1], 2);
  if (seconds === null) die(`invalid seconds: ${args[1]}`, 1);

  fs.mkdirSync(path.dirname(path.resolve(out)), { recursive: true });

  const duration = String(seconds);
  const r = run(ffmpeg, [
    '-hide_banner', '-loglevel', 'error', '-y',
    '-f', 'lavfi', '-i', `testsrc2=size=640x360:rate=30:duration=${duration}`,
    '-f', 'lavfi', '-i', `sine=frequency=440:sample_rate=48000:duration=${duration}`,
    '-c:v', 'libvpx-vp9', '-b:v', '1M', '-deadline', 'realtime', '-cpu-used', '5',
    '-pix_fmt', 'yuv420p',
    '-c:a', 'libopus', '-b:a', '96k',
    '-shortest',
    out,
  ]);
  if (r.code !== 0) die(`ffmpeg make-webm failed (exit=${r.code}):\n${r.out}`, 2);
  if (!fs.existsSync(out)) die(`ffmpeg reported success but output missing: ${out}`, 2);
  process.stdout.write(`OK make-webm out=${out} seconds=${seconds} codec=libvpx-vp9/opus\n`);
}

// 转封装/转码为 mp4 并加 faststart（模拟服务端转码 + 文件修复）
function cmdTranscode(ffmpeg, args) {
  const [input, out] = args;
  if (!input || !out) die('usage: transcode <in.webm> <out.mp4>', 1);
  if (!fs.existsSync(input)) die(`input not found: ${input}`, 1);

  fs.mkdirSync(path.dirname(path.resolve(out)), { recursive: true });

  const r = run(ffmpeg, [
    '-hide_banner', '-loglevel', 'error', '-y',
    '-i', input,
    '-c:v', 'libx264', '-pix_fmt', 'yuv420p',
    '-c:a', 'aac', '-b:a', '128k',
    '-movflags', '+faststart',
    out,
  ]);
  if (r.code !== 0) die(`ffmpeg transcode failed (exit=${r.code}):\n${r.out}`, 2);
  if (!fs.existsSync(out)) die(`ffmpeg reported success but output missing: ${out}`, 2);
  process.stdout.write(`OK transcode in=${input} out=${out} faststart=1 codec=libx264/aac\n`);
}

// 用 ffprobe 打印流信息与时长
function cmdVerify(ffprobe, args) {
  const file = args[0];
  if (!file) die('usage: verify <file>', 1);
  if (!fs.existsSync(file)) die(`file not found: ${file}`, 1);

  const r = run(ffprobe, [
    '-v', 'error',
    '-print_format', 'json',
    '-show_format', '-show_streams',
    file,
  ]);
  if (r.code !== 0) die(`ffprobe failed (exit=${r.code}):\n${r.out}`, 2);

  let info;
  try {
    info = JSON.parse(r.out);
  } catch (e) {
    die(`ffprobe output is not valid JSON: ${e.message}`, 2);
  }

  const streams = Array.isArray(info.streams) ? info.streams : [];
  const video = streams.find((s) => s.codec_type === 'video');
  const audio = streams.find((s) => s.codec_type === 'audio');
  const duration = info.format && info.format.duration ? Number(info.format.duration) : NaN;

  process.stdout.write(`Streams: ${streams.length}\n`);
  if (video) {
    process.stdout.write(`Video: ${video.codec_name} ${video.width}x${video.height}\n`);
  } else {
    process.stdout.write('Video: none\n');
  }
  if (audio) {
    process.stdout.write(`Audio: ${audio.codec_name} ${audio.sample_rate}Hz ${audio.channels}ch\n`);
  } else {
    process.stdout.write('Audio: none\n');
  }
  process.stdout.write(`Duration: ${Number.isFinite(duration) ? duration : 'N/A'}\n`);
}

// ---------- 入口 ----------

function main() {
  const { ffmpeg, rest } = parseGlobal(process.argv.slice(2));
  const ffprobe = resolveFfprobe(ffmpeg);

  const sub = rest[0];
  const args = rest.slice(1);

  switch (sub) {
    case 'make-webm':
      cmdMakeWebm(ffmpeg, args);
      break;
    case 'transcode':
      cmdTranscode(ffmpeg, args);
      break;
    case 'verify':
      cmdVerify(ffprobe, args);
      break;
    case undefined:
    case '-h':
    case '--help':
      process.stdout.write(
        'record_tool.js <command> [args]\n' +
        '  make-webm <out.webm> [seconds]   synthesize a WebM (VP9+Opus) as a recording artifact\n' +
        '  transcode <in.webm> <out.mp4>    transcode to mp4 with -movflags +faststart\n' +
        '  verify    <file>                 ffprobe: Streams/Video/Audio/Duration\n' +
        'global: --ffmpeg <path>  (or env AV_FFMPEG)'
      );
      process.stdout.write('\n');
      process.exit(sub === undefined ? 1 : 0);
      break;
    default:
      die(`unknown command: ${sub}`, 1);
  }
}

main();

/**
 * PC Browser + UDP Fault-Injection Harness for esp_peer peer_demo UT.
 *
 * Scenarios (--scenario):
 *   retrans      Issues #213 & #214 (controlled DTLS client, drops ClientHello for --drop-hs-ms,
 *                then waits --quiet-ms > 1000ms and verifies 0 SCTP retransmits + bulk SCTP)
 *   controlling  ESP32 controlling/offerer role + bulk SCTP + quiet check
 *   stun         STUN-only ICE (stun:<host>:3478) + bulk SCTP
 *   turn-udp     TURN-UDP relay-only (turn:<host>:3478?transport=udp) + bulk SCTP
 *   turn-tcp     TURN-TCP relay-only (turn:<host>:3478?transport=tcp) + bulk SCTP
 *   turns        TURNS-TLS relay-only (turns:<host>:5349?transport=tcp) + bulk SCTP
 *   sctp-drop    Drops SCTP/DTLS AppData packets in both directions + verifies recovery
 *   nack         Audio RTP send/recv with dropped RTP packets + RTCP NACK recovery check
 */
import dgram from 'dgram';
import http from 'http';
import os from 'os';
import { existsSync, readdirSync } from 'fs';
import { createRequire } from 'module';
import { dirname, join } from 'path';
import { fileURLToPath } from 'url';

const __dirname = dirname(fileURLToPath(import.meta.url));
const require = createRequire(import.meta.url);
let puppeteer;
try {
  puppeteer = require('puppeteer');
} catch {
  const candidates = [
    process.env.PUPPETEER_MODULE_PATH,
    '/home/tempo/test/esp-webrtc/components/pctest/sctp_ut/browser_webrtc/node_modules/puppeteer',
    join(__dirname, '../../../../solutions/local_jpeg_stream/ut/node_modules/puppeteer'),
  ].filter(Boolean);
  for (const cand of candidates) {
    if (existsSync(cand)) {
      puppeteer = require(cand);
      break;
    }
  }
  if (!puppeteer) {
    throw new Error('puppeteer not found; run "npm install" in ut/ or set PUPPETEER_MODULE_PATH');
  }
}

function arg(name, fallback) {
  const i = process.argv.indexOf(name);
  if (i >= 0 && process.argv[i + 1]) return process.argv[i + 1];
  return fallback;
}
function hasFlag(name) {
  return process.argv.includes(name);
}

function detectLanIp() {
  const ifaces = os.networkInterfaces();
  for (const list of Object.values(ifaces)) {
    for (const info of list || []) {
      if (info.family === 'IPv4' && !info.internal) {
        return info.address;
      }
    }
  }
  return '127.0.0.1';
}

function findCachedChrome() {
  if (process.env.PUPPETEER_EXECUTABLE_PATH && existsSync(process.env.PUPPETEER_EXECUTABLE_PATH)) {
    return process.env.PUPPETEER_EXECUTABLE_PATH;
  }
  const home = process.env.HOME || '';
  const roots = [process.env.PUPPETEER_CACHE_DIR, home ? join(home, '.cache', 'puppeteer') : ''].filter(Boolean);
  for (const root of roots) {
    const chromeRoot = join(root, 'chrome');
    if (!existsSync(chromeRoot)) continue;
    let versions = [];
    try {
      versions = readdirSync(chromeRoot).filter((d) => d.startsWith('linux-')).sort().reverse();
    } catch {
      continue;
    }
    for (const ver of versions) {
      const cand = join(chromeRoot, ver, 'chrome-linux64', 'chrome');
      if (existsSync(cand)) return cand;
    }
  }
  return undefined;
}

const scenario = arg('--scenario', 'retrans');
const hostIp = arg('--host', process.env.UT_HOST_IP || detectLanIp());
const httpPort = Number(arg('--port', process.env.UT_HTTP_PORT || '8080'));
const turnHost = arg('--turn-host', hostIp);
const turnUser = arg('--turn-user', 'espuser');
const turnPass = arg('--turn-pass', 'esppass');
const dropHsMs = Number(arg('--drop-hs-ms', scenario === 'retrans' ? '4500' : (scenario === 'controlling' ? '1500' : '0')));
const quietMs = Number(arg('--quiet-ms', '1500'));
const recvTimeoutMs = Number(arg('--recv-timeout-ms', '100'));
const browserTurnTcp = hasFlag('--browser-turn-tcp');
const waitMs = Number(arg('--wait-ms', String(Math.max(35000, dropHsMs + 25000))));

const useProxy = ['retrans', 'controlling', 'sctp-drop', 'nack'].includes(scenario);
const espIsOffer = scenario === 'controlling';
const useAudio = scenario === 'nack' || scenario === 'twcc';
const useTwcc = scenario === 'twcc';
const useRemb = scenario === 'remb';

function buildEspConfig() {
  const base = {
    role: espIsOffer ? 'offer' : 'answer',
    ice_mode: scenario,
    ice_url: '',
    ice_user: '',
    ice_pass: '',
    relay_only: false,
    tcp_support: scenario === 'turn-tcp' || scenario === 'turns',
    audio: useAudio,
    video: useRemb,
    twcc: useTwcc,
    remb: useRemb,
    recv_timeout_ms: recvTimeoutMs,
  };
  if (scenario === 'stun') {
    base.ice_url = `stun:${turnHost}:3478`;
  } else if (scenario === 'turn-udp') {
    base.ice_url = `turn:${turnHost}:3478?transport=udp`;
    base.ice_user = turnUser;
    base.ice_pass = turnPass;
    base.relay_only = true;
  } else if (scenario === 'turn-tcp') {
    base.ice_url = `turn:${turnHost}:3478?transport=tcp`;
    base.ice_user = turnUser;
    base.ice_pass = turnPass;
    base.relay_only = true;
  } else if (scenario === 'turns') {
    base.ice_url = `turns:${turnHost}:5349?transport=tcp`;
    base.ice_user = turnUser;
    base.ice_pass = turnPass;
    base.relay_only = true;
  }
  return base;
}

function buildBrowserIceConfig() {
  if (scenario === 'stun') {
    return { iceServers: [{ urls: `stun:${turnHost}:3478` }], iceTransportPolicy: 'all' };
  }
  if (scenario === 'turn-udp') {
    return {
      iceServers: [{ urls: `turn:${turnHost}:3478?transport=udp`, username: turnUser, credential: turnPass }],
      iceTransportPolicy: 'relay',
    };
  }
  if (scenario === 'turn-tcp') {
    return {
      iceServers: [{ urls: `turn:${turnHost}:3478?transport=tcp`, username: turnUser, credential: turnPass }],
      iceTransportPolicy: 'relay',
    };
  }
  if (scenario === 'turns') {
    const url = browserTurnTcp ? `turn:${turnHost}:3478?transport=tcp` : `turns:${turnHost}:5349?transport=tcp`;
    return {
      iceServers: [{ urls: url, username: turnUser, credential: turnPass }],
      iceTransportPolicy: 'relay',
    };
  }
  return { iceServers: [] };
}

function emit(obj) {
  console.log(JSON.stringify(obj));
}

function rewriteSdpCandidates(sdp, targetIp, targetPort) {
  const lines = sdp.split(/\r?\n/);
  const out = [];
  let emittedUdpHost = false;
  for (const line of lines) {
    if (line.startsWith('c=IN IP4 ')) {
      out.push(`c=IN IP4 ${targetIp}`);
    } else if (line.startsWith('a=candidate:')) {
      const parts = line.split(' ');
      if (parts.length >= 8 && parts[2].toLowerCase() === 'udp' && parts[7] === 'host') {
        if (!emittedUdpHost) {
          parts[4] = targetIp;
          parts[5] = String(targetPort);
          out.push(parts.join(' '));
          emittedUdpHost = true;
        }
      }
    } else {
      out.push(line);
    }
  }
  return out.join('\r\n');
}

function extractHostEndpoint(sdp) {
  for (const line of sdp.split(/\r?\n/)) {
    if (line.startsWith('a=candidate:')) {
      const parts = line.split(' ');
      if (parts.length >= 8 && parts[2].toLowerCase() === 'udp') {
        return { address: parts[4], port: Number(parts[5]) };
      }
    }
  }
  return null;
}

function isRtpPacket(msg) {
  if (msg.length < 12) return false;
  const b0 = msg[0];
  if (b0 < 128 || b0 > 191) return false;
  const pt = msg[1] & 0x7f;
  /* RTCP PT 200..206 maps to 72..78 in 7 bits; audio RTP is PT 8/111/etc. */
  return pt < 72 || pt > 79;
}

async function main() {
  const espConfig = buildEspConfig();
  let lanSock = null;
  let localSock = null;
  let lanPort = 0;
  let localPort = 0;

  let espAddr = null;
  let browserAddr = null;
  let hsDropStartMs = 0;
  let chCount = 0;
  const chTimesMs = [];
  let probeActive = false;
  let probeAppPkts = 0;

  let sctpDropArmed = false;
  let appOutCount = 0;
  let appInCount = 0;
  let sctpDroppedOut = 0;
  let sctpDroppedIn = 0;

  let rtpDropArmed = false;
  let rtpOutCount = 0;
  let rtpInCount = 0;
  let rtpDroppedOut = 0;
  let rtpDroppedIn = 0;

  if (useProxy) {
    lanSock = dgram.createSocket('udp4');
    localSock = dgram.createSocket('udp4');
    await Promise.all([
      new Promise((resolve) => lanSock.bind(0, '0.0.0.0', resolve)),
      new Promise((resolve) => localSock.bind(0, '127.0.0.1', resolve)),
    ]);
    lanPort = lanSock.address().port;
    localPort = localSock.address().port;

    lanSock.on('message', (msg, rinfo) => {
      espAddr = { address: rinfo.address, port: rinfo.port };
      const b0 = msg[0];
      if (b0 === 22) {
        if (scenario === 'retrans') {
          if (hsDropStartMs === 0) hsDropStartMs = Date.now();
          const elapsed = Date.now() - hsDropStartMs;
          chCount++;
          chTimesMs.push(elapsed);
          if (dropHsMs > 0 && elapsed < dropHsMs) {
            emit({ type: 'drop_dtls_hs', ch_idx: chCount, elapsed_ms: elapsed, len: msg.length });
            return;
          }
          emit({ type: 'pass_dtls_hs', ch_idx: chCount, elapsed_ms: elapsed, len: msg.length });
        } else {
          chCount++;
          chTimesMs.push(hsDropStartMs ? (Date.now() - hsDropStartMs) : 0);
          emit({ type: 'pass_dtls_hs', ch_idx: chCount, elapsed_ms: chTimesMs[chTimesMs.length - 1], len: msg.length });
        }
      } else if (scenario === 'sctp-drop' && sctpDropArmed && b0 === 23 && msg.length > 100) {
        appInCount++;
        if (appInCount === 2 || appInCount === 5) {
          sctpDroppedIn++;
          emit({ type: 'drop_sctp_in', ord: appInCount, len: msg.length });
          return;
        }
      } else if (scenario === 'nack' && rtpDropArmed && isRtpPacket(msg)) {
        rtpInCount++;
        if (rtpInCount === 10 || rtpInCount === 11 || rtpInCount === 20) {
          rtpDroppedIn++;
          emit({ type: 'drop_rtp_in', ord: rtpInCount, len: msg.length });
          return;
        }
      }
      if (browserAddr) {
        localSock.send(msg, browserAddr.port, browserAddr.address);
      }
    });

    localSock.on('message', (msg, rinfo) => {
      browserAddr = { address: rinfo.address, port: rinfo.port };
      const b0 = msg[0];
      if (scenario === 'controlling' && dropHsMs > 0 && chCount >= 2 && (b0 === 20 || b0 === 22)) {
        if (hsDropStartMs === 0) hsDropStartMs = Date.now();
        const elapsed = Date.now() - hsDropStartMs;
        if (elapsed < dropHsMs) {
          emit({ type: 'drop_browser_dtls', b0, elapsed_ms: elapsed, len: msg.length });
          return;
        }
      }
      if (probeActive && b0 === 23) {
        probeAppPkts++;
      }
      if (scenario === 'sctp-drop' && sctpDropArmed && b0 === 23 && msg.length > 100) {
        appOutCount++;
        if (appOutCount === 2 || appOutCount === 5 || appOutCount === 8) {
          sctpDroppedOut++;
          emit({ type: 'drop_sctp_out', ord: appOutCount, len: msg.length });
          return;
        }
      } else if (scenario === 'nack' && rtpDropArmed && isRtpPacket(msg)) {
        rtpOutCount++;
        if (rtpOutCount === 10 || rtpOutCount === 11 || rtpOutCount === 20) {
          rtpDroppedOut++;
          emit({ type: 'drop_rtp_out', ord: rtpOutCount, len: msg.length });
          return;
        }
      }
      if (espAddr) {
        lanSock.send(msg, espAddr.port, espAddr.address);
      }
    });
  }

  let browserOfferSdp = '';
  let browserAnswerSdp = '';
  let resolveEspOffer = null;
  let resolveEspAnswer = null;
  const espOfferPromise = new Promise((resolve) => { resolveEspOffer = resolve; });
  const espAnswerPromise = new Promise((resolve) => { resolveEspAnswer = resolve; });

  const server = http.createServer((req, res) => {
    if (req.method === 'GET' && req.url === '/config') {
      res.writeHead(200, { 'Content-Type': 'application/json' });
      res.end(JSON.stringify(espConfig));
      return;
    }
    if (req.method === 'GET' && req.url === '/offer') {
      if (!browserOfferSdp) {
        res.writeHead(503);
        res.end('offer not ready');
        return;
      }
      res.writeHead(200, { 'Content-Type': 'application/sdp' });
      res.end(browserOfferSdp);
      return;
    }
    if (req.method === 'POST' && req.url === '/offer') {
      let body = '';
      req.on('data', (c) => { body += c.toString('utf8'); });
      req.on('end', () => {
        res.writeHead(200, { 'Content-Type': 'text/plain' });
        res.end('ok');
        if (resolveEspOffer) {
          const fn = resolveEspOffer;
          resolveEspOffer = null;
          fn(body);
        }
      });
      return;
    }
    if (req.method === 'GET' && req.url === '/answer') {
      if (!browserAnswerSdp) {
        res.writeHead(503);
        res.end('answer not ready');
        return;
      }
      res.writeHead(200, { 'Content-Type': 'application/sdp' });
      res.end(browserAnswerSdp);
      return;
    }
    if (req.method === 'POST' && req.url === '/answer') {
      let body = '';
      req.on('data', (c) => { body += c.toString('utf8'); });
      req.on('end', () => {
        res.writeHead(200, { 'Content-Type': 'text/plain' });
        res.end('ok');
        if (resolveEspAnswer) {
          const fn = resolveEspAnswer;
          resolveEspAnswer = null;
          fn(body);
        }
      });
      return;
    }
    res.writeHead(404);
    res.end('not found');
  });

  await new Promise((resolve) => server.listen(httpPort, '0.0.0.0', resolve));
  emit({
    type: 'ready',
    scenario,
    role: espConfig.role,
    signaling_url: `http://${hostIp}:${httpPort}`,
    udp_proxy: useProxy ? `${hostIp}:${lanPort}` : null,
    drop_hs_ms: dropHsMs,
  });

  const chromeArgs = [
    '--no-sandbox',
    '--disable-setuid-sandbox',
    '--use-fake-ui-for-media-stream',
    '--use-fake-device-for-media-stream',
    '--autoplay-policy=no-user-gesture-required',
    '--disable-features=WebRtcHideLocalIpsWithMdns',
  ];
  const browser = await puppeteer.launch({
    headless: process.env.BROWSER_HEADLESS !== '0',
    executablePath: findCachedChrome(),
    args: chromeArgs,
  });

  try {
    const page = await browser.newPage();
    page.on('console', (m) => emit({ type: 'browser_log', text: m.text() }));
    await page.setContent('<!doctype html><html><body></body></html>');

    const iceCfg = buildBrowserIceConfig();
    await page.evaluate(async ({ iceCfg, useAudio, useRemb }) => {
      window.__ut = { open: false, msgs: [], resolvers: [], espBulks: [] };
      const pc = new RTCPeerConnection(iceCfg);
      window.__ut.pc = pc;

      if (useRemb) {
        pc.addTransceiver('video', { direction: 'recvonly' });
      }
      if (useAudio) {
        const ctx = new AudioContext();
        const osc = ctx.createOscillator();
        osc.frequency.value = 440;
        const dst = ctx.createMediaStreamDestination();
        osc.connect(dst);
        osc.start();
        dst.stream.getAudioTracks().forEach((tr) => pc.addTrack(tr, dst.stream));
      }

      const bindDc = (dc) => {
        window.__ut.dc = dc;
        dc.binaryType = 'arraybuffer';
        dc.onopen = () => { window.__ut.open = true; };
        dc.onmessage = (ev) => {
          if (typeof ev.data === 'string') {
            const text = ev.data;
            if (window.__ut.resolvers.length > 0) {
              window.__ut.resolvers.shift()(text);
            } else {
              window.__ut.msgs.push(text);
            }
          } else {
            const u8 = new Uint8Array(ev.data);
            const hdr = new TextDecoder().decode(u8.slice(0, Math.min(32, u8.length)));
            const m = /^ESPBULK:(\d+):(\d+):/.exec(hdr);
            let ok = false;
            if (m && Number(m[2]) === u8.length) {
              const idx = Number(m[1]);
              const off = m[0].length;
              ok = true;
              for (let i = off; i < u8.length; i++) {
                if (u8[i] !== ((idx + i) & 0xff)) { ok = false; break; }
              }
            }
            window.__ut.espBulks.push({ len: u8.length, ok });
          }
        };
      };
      window.__ut.bindDc = bindDc;
      pc.ondatachannel = (ev) => bindDc(ev.channel);

      window.__ut.nextMsg = (timeoutMs) => new Promise((resolve, reject) => {
        if (window.__ut.msgs.length > 0) {
          resolve(window.__ut.msgs.shift());
          return;
        }
        const t = setTimeout(() => reject(new Error('dc message timeout')), timeoutMs);
        window.__ut.resolvers.push((msg) => { clearTimeout(t); resolve(msg); });
      });
      window.__ut.waitEspBulk = (count, timeoutMs) => new Promise((resolve, reject) => {
        const deadline = Date.now() + timeoutMs;
        const tick = () => {
          if (window.__ut.espBulks.length >= count) resolve(window.__ut.espBulks);
          else if (Date.now() > deadline) reject(new Error('esp bulk timeout'));
          else setTimeout(tick, 50);
        };
        tick();
      });
    }, { iceCfg, useAudio, useRemb });

    if (espIsOffer) {
      const espOfferRaw = await Promise.race([
        espOfferPromise,
        new Promise((_, reject) => setTimeout(() => reject(new Error('timeout waiting for ESP32 /offer')), waitMs)),
      ]);
      if (useProxy) {
        const parsed = extractHostEndpoint(espOfferRaw);
        if (parsed) espAddr = parsed;
      }
      const offerForBrowser = useProxy ? rewriteSdpCandidates(espOfferRaw, '127.0.0.1', localPort) : espOfferRaw;
      const rawAnswer = await page.evaluate(async (sdp) => {
        const pc = window.__ut.pc;
        await pc.setRemoteDescription({ type: 'offer', sdp });
        const gatherDone = new Promise((resolve) => {
          if (pc.iceGatheringState === 'complete') resolve();
          pc.onicegatheringstatechange = () => { if (pc.iceGatheringState === 'complete') resolve(); };
          setTimeout(resolve, 4000);
        });
        const ans = await pc.createAnswer();
        await pc.setLocalDescription(ans);
        await gatherDone;
        return pc.localDescription.sdp;
      }, offerForBrowser);
      browserAnswerSdp = useProxy ? rewriteSdpCandidates(rawAnswer, hostIp, lanPort) : rawAnswer;
      emit({ type: 'answer_ready', bytes: browserAnswerSdp.length });
    } else {
      const rawOffer = await page.evaluate(async (stripTwcc) => {
        const pc = window.__ut.pc;
        window.__ut.bindDc(pc.createDataChannel('ut'));
        const gatherDone = new Promise((resolve) => {
          if (pc.iceGatheringState === 'complete') resolve();
          pc.onicegatheringstatechange = () => { if (pc.iceGatheringState === 'complete') resolve(); };
          setTimeout(resolve, 4000);
        });
        const offer = await pc.createOffer();
        let sdp = offer.sdp;
        if (stripTwcc) {
          sdp = sdp
            .split(/\r?\n/)
            .filter((l) => !l.includes('transport-wide-cc') && !/rtcp-fb:.*transport-cc/.test(l))
            .join('\r\n');
        }
        await pc.setLocalDescription({ type: 'offer', sdp });
        await gatherDone;
        return pc.localDescription.sdp;
      }, useRemb);
      browserOfferSdp = useProxy ? rewriteSdpCandidates(rawOffer, hostIp, lanPort) : rawOffer;
      emit({ type: 'offer_ready', bytes: browserOfferSdp.length });

      const espAnswerRaw = await Promise.race([
        espAnswerPromise,
        new Promise((_, reject) => setTimeout(() => reject(new Error('timeout waiting for ESP32 /answer')), waitMs)),
      ]);
      if (useProxy) {
        const parsed = extractHostEndpoint(espAnswerRaw);
        if (parsed) espAddr = parsed;
      }
      const ansForBrowser = useProxy ? rewriteSdpCandidates(espAnswerRaw, '127.0.0.1', localPort) : espAnswerRaw;
      await page.evaluate(async (sdp) => {
        await window.__ut.pc.setRemoteDescription({ type: 'answer', sdp });
      }, ansForBrowser);
    }

    await page.waitForFunction(() => window.__ut.open === true, { timeout: waitMs });
    emit({ type: 'dc_open', ch_count: chCount, ch_times_ms: chTimesMs });

    const warmEcho = await page.evaluate(async () => {
      window.__ut.dc.send('warm');
      return await window.__ut.nextMsg(5000);
    });
    if (warmEcho !== 'echo:warm') {
      throw new Error(`unexpected warm echo: ${warmEcho}`);
    }

    let quietRttMs = 0;
    if (scenario === 'retrans' || scenario === 'controlling') {
      await new Promise((resolve) => setTimeout(resolve, quietMs));
      probeActive = true;
      const t0 = Date.now();
      const quietEcho = await page.evaluate(async () => {
        window.__ut.dc.send('after-quiet');
        return await window.__ut.nextMsg(5000);
      });
      quietRttMs = Date.now() - t0;
      probeActive = false;
      if (quietEcho !== 'echo:after-quiet') {
        throw new Error(`unexpected quiet echo: ${quietEcho}`);
      }
    }

    if (scenario === 'sctp-drop') {
      sctpDropArmed = true;
    }

    /* Send 4 x 8192-byte deterministic SCTP bulk messages Browser -> ESP32. */
    const bulkAcks = await page.evaluate(async () => {
      const acks = [];
      for (let k = 0; k < 4; k++) {
        const hdr = `BULK:${k}:8192:`;
        const buf = new Uint8Array(8192);
        const enc = new TextEncoder().encode(hdr);
        buf.set(enc, 0);
        for (let i = enc.length; i < 8192; i++) buf[i] = (k + i) & 0xff;
        window.__ut.dc.send(buf);
        const ack = await window.__ut.nextMsg(10000);
        acks.push(ack);
      }
      return acks;
    });
    for (let k = 0; k < 4; k++) {
      if (bulkAcks[k] !== `bulk_ok:${k}:8192`) {
        throw new Error(`bulk msg ${k} failed: ${bulkAcks[k]}`);
      }
    }

    /* Request 8192-byte bulk message ESP32 -> Browser. */
    const espBulks = await page.evaluate(async () => {
      window.__ut.dc.send('__ut_send_bulk__:1:8192');
      return await window.__ut.waitEspBulk(1, 10000);
    });
    if (!espBulks[0] || !espBulks[0].ok || espBulks[0].len !== 8192) {
      throw new Error(`esp bulk failed: ${JSON.stringify(espBulks)}`);
    }
    sctpDropArmed = false;

    let nackStats = null;
    if (scenario === 'nack') {
      rtpDropArmed = true;
      await new Promise((resolve) => setTimeout(resolve, 3000));
      rtpDropArmed = false;
      nackStats = await page.evaluate(async () => {
        window.__ut.dc.send('__ut_stats__');
        const espStats = await window.__ut.nextMsg(5000);
        const stats = await window.__ut.pc.getStats();
        let inboundPkts = 0;
        let inboundNack = 0;
        let outboundRetx = 0;
        for (const r of stats.values()) {
          if (r.type === 'inbound-rtp' && r.kind === 'audio') {
            inboundPkts = r.packetsReceived || 0;
            inboundNack = r.nackCount || 0;
          }
          if (r.type === 'outbound-rtp' && r.kind === 'audio') {
            outboundRetx = r.retransmittedPacketsSent || 0;
          }
        }
        return { espStats, inboundPkts, inboundNack, outboundRetx };
      });
      emit({ type: 'nack_stats', ...nackStats, rtpDroppedIn, rtpDroppedOut });
      if (nackStats.inboundPkts < 20) {
        throw new Error(`nack scenario too few inbound audio packets: ${nackStats.inboundPkts}`);
      }
    }

    let ccStats = null;
    if (scenario === 'twcc' || scenario === 'remb') {
      await new Promise((resolve) => setTimeout(resolve, scenario === 'remb' ? 5000 : 3000));
      ccStats = await page.evaluate(async () => {
        window.__ut.dc.send('__ut_stats__');
        const espStats = await window.__ut.nextMsg(5000);
        const stats = await window.__ut.pc.getStats();
        let inboundVideoPkts = 0;
        let inboundAudioPkts = 0;
        for (const r of stats.values()) {
          if (r.type === 'inbound-rtp' && r.kind === 'video') {
            inboundVideoPkts = r.packetsReceived || 0;
          }
          if (r.type === 'inbound-rtp' && r.kind === 'audio') {
            inboundAudioPkts = r.packetsReceived || 0;
          }
        }
        return { espStats, inboundVideoPkts, inboundAudioPkts };
      });
      emit({ type: 'cc_stats', scenario, ...ccStats });
      const mTwcc = /twcc_cnt=(\d+),twcc_bps=(\d+)/.exec(ccStats.espStats || '');
      const mRemb = /remb_cnt=(\d+),remb_bps=(\d+)/.exec(ccStats.espStats || '');
      if (scenario === 'twcc' && (!mTwcc || Number(mTwcc[1]) < 1 || Number(mTwcc[2]) < 1000)) {
        throw new Error(`twcc scenario missing TWCC reports: ${ccStats.espStats}`);
      }
      if (scenario === 'remb' && (!mRemb || Number(mRemb[1]) < 1 || Number(mRemb[2]) < 10000)) {
        throw new Error(`remb scenario missing REMB reports: ${ccStats.espStats} (vidRx=${ccStats.inboundVideoPkts})`);
      }
    }

    const iceStats = await page.evaluate(async () => {
      const stats = await window.__ut.pc.getStats();
      for (const r of stats.values()) {
        if (r.type === 'candidate-pair' && (r.selected || r.state === 'succeeded')) {
          const lc = stats.get(r.localCandidateId);
          const rc = stats.get(r.remoteCandidateId);
          return {
            localType: lc && lc.candidateType,
            remoteType: rc && rc.candidateType,
            localProtocol: lc && lc.protocol,
            relayProtocol: lc && lc.relayProtocol,
          };
        }
      }
      return null;
    });

    await page.evaluate(async () => {
      window.__ut.dc.send('__ut_done__');
      await window.__ut.nextMsg(3000).catch(() => null);
    });

    if (scenario === 'retrans' && dropHsMs >= 3500 && chCount < 3) {
      throw new Error(`Issue #214 failed: expected >= 3 ClientHellos during ${dropHsMs}ms drop, got ${chCount}`);
    }
    if ((scenario === 'retrans' || scenario === 'controlling') && probeAppPkts !== 1) {
      throw new Error(`Issue #213 failed: expected 1 DTLS AppData packet after quiet, got ${probeAppPkts}`);
    }
    if (scenario === 'sctp-drop' && (sctpDroppedIn < 1 || sctpDroppedOut < 1)) {
      throw new Error(`sctp-drop did not drop packets in=${sctpDroppedIn} out=${sctpDroppedOut}`);
    }
    if (scenario === 'turn-udp' && (!iceStats || (iceStats.localType !== 'relay' && iceStats.remoteType !== 'relay'))) {
      throw new Error(`turn-udp did not select relay: ${JSON.stringify(iceStats)}`);
    }
    if (scenario === 'turn-tcp' && (!iceStats || iceStats.relayProtocol !== 'tcp')) {
      throw new Error(`turn-tcp did not allocate TCP relay: ${JSON.stringify(iceStats)}`);
    }

    emit({
      type: 'result',
      ok: true,
      scenario,
      drop_hs_ms: dropHsMs,
      ch_count: chCount,
      ch_times_ms: chTimesMs,
      quiet_rtt_ms: quietRttMs,
      probe_app_pkts: probeAppPkts,
      sctp_dropped_in: sctpDroppedIn,
      sctp_dropped_out: sctpDroppedOut,
      rtp_dropped_in: rtpDroppedIn,
      rtp_dropped_out: rtpDroppedOut,
      nack_stats: nackStats,
      cc_stats: ccStats,
      ice_stats: iceStats,
    });
  } finally {
    await browser.close();
    server.close();
    if (lanSock) lanSock.close();
    if (localSock) localSock.close();
  }
}

main().catch((err) => {
  emit({ type: 'result', ok: false, scenario, error: String(err && err.stack ? err.stack : err) });
  process.exit(1);
});

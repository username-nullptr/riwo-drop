// The desktop brokers connections and requested ranges. File contents stay in this browser until requested.
let onDemand = false;
const outgoing = new Set();
const recentDownloads = new Map();
const webBlock = 512*1024;

async function fileDigest(blob,signal,preparing = false) {
  const hash = await hashwasm.createSHA256();
  const block = 2*1024*1024;
  for (let start=0; start<blob.size; start+=block) {
    if (preparing && resumeUpload) await pausePromise;
    if (signal.aborted) throw Error('已取消');
    const bytes = await blob.slice(start,start+block).arrayBuffer();
    hash.update(new Uint8Array(bytes));
    if (preparing && !resumeUpload) {
      const percent = Math.floor(100*(start+bytes.byteLength)/blob.size);
      $('progress').value = percent;
      $('percent').textContent = '正在准备 '+percent+'% · '+size(blob.size);
    }
  }
  return hash.digest();
}

// Report a format hint only. Never send the sampled bytes in a manifest.
function audioFormat(bytes,name) {
  const header = String.fromCharCode(...bytes.subarray(0,192));
  if (header.startsWith('RIFF') && header.slice(8,12)==='WAVE') return 'wav';
  if (header.startsWith('fLaC')) return 'flac';
  if (header.startsWith('OggS') && (/OpusHead|vorbis/.test(header) || /\.(ogg|oga|opus)$/i.test(name))) return 'ogg';
  if (header.slice(4,8)==='ftyp' && (/^M4[AB]/.test(header.slice(8)) || /\.m4[ab]$/i.test(name))) return 'm4a';
  if (bytes.length>=10 && /^ID3[\x02-\x04]/.test(header)) return /\.aac$/i.test(name) ? 'aac' : 'mp3';
  if (bytes.length>=4 && bytes[0]===255 && (bytes[1]&224)===224) {
    if ((bytes[1]&246)===240) return 'aac';
    if ((bytes[1]&6)===2 && (bytes[1]&24)!==8 && (bytes[2]&240)!==240 && (bytes[2]&12)!==12) return 'mp3';
  }
  return '';
}

async function publishFile(row,replace,signal) {
  const {blob,sha256,localId} = row;
  const prefix = new Uint8Array(await blob.slice(0,4096).arrayBuffer());
  let text = false;
  try {
    const encoding = prefix[0]===255 && prefix[1]===254 ? 'utf-16le' :
                     prefix[0]===254 && prefix[1]===255 ? 'utf-16be' : 'utf-8';
    const sample = new TextDecoder(encoding,{fatal:true}).decode(prefix,{stream:prefix.length<blob.size});
    text = !/[\x00-\x08\x0e-\x1f\x7f-\x84\x86-\x9f]/.test(sample);
  } catch {}
  const note = row.note ? new TextDecoder().decode(prefix.slice(0,192),{stream:true}) : '';
  const image = !!imageType(prefix,blob.size);
  const pdf = !row.note && /^\n?%PDF-/.test(String.fromCharCode(...prefix.subarray(0,6)));
  const audio = row.note || image || pdf ? '' : audioFormat(prefix,blob.name);
  const body = JSON.stringify({name:blob.name,size:blob.size,sha256,note,text:text && !image && !pdf && !audio,
    image,pdf,audio,replace:replace?.sha256});
  for (let attempt=0; !signal.aborted; ++attempt) {
    if (resumeUpload) await pausePromise;
    if (signal.aborted) break;
    $('percent').textContent = '正在发布…';
    try {
      const res = await fetch(base+'/publish',{method:'POST',redirect:'error',signal,
        headers:{...headers,'Content-Type':'application/json','X-Riwo-Item':localId},body});
      if (res.status===201) return await res.text();
      if (res.status<500) throw Object.assign(Error(res.status===413 ? '分享项数已满' :
        res.status===409 ? '分享已更改，请刷新后重试' : '无法发布，请检查分享权限'),{permanent:true});
    } catch (error) {
      if (error.permanent) throw error;
      if (signal.aborted) break;
    }
    $('percent').textContent = '等待重连…';
    await backoff(attempt,signal);
  }
  throw Error('已取消');
}

function localBlob(file) {
  if (!file.mine || !file.onDemand) return;
  for (const row of shares.values())
    if (row.host===host && row.id===file.id && row.sha256===file.sha256) return row.blob;
}

function advertise(published) {
  if (socket?.readyState!==1) return;
  // Another tab may have replaced a note. Only offer versions we actually hold.
  const ids = files.filter(localBlob).map(file => file.id);
  if (published && !ids.includes(published)) ids.push(published);
  socket.send(JSON.stringify(ids));
  const stale = transfer => !files.some(f => f.mine && f.id===transfer.id && f.sha256===transfer.sha256);
  for (const transfer of outgoing) if (stale(transfer)) transfer.close(false);
  clearRecentDownloads(stale);
}

let idleSpeed;
function sentBytes(n) {
  const label = $('sendSpeed');
  $('sending').hidden = false;
  const meter = meters.get(label) || startMeter(label);
  meter.bytes += n;
  clearTimeout(idleSpeed);
  idleSpeed = setTimeout(clearSendSpeed,1300);
}
function clearSendSpeed() {
  clearTimeout(idleSpeed);
  stopMeter($('sendSpeed'));
  $('sending').hidden = true;
}
function stopServing(id) {
  const matches = transfer => !id || transfer.id===id;
  for (const transfer of outgoing) if (matches(transfer)) transfer.close(false);
  clearRecentDownloads(matches);
  if (!id || !outgoing.size) clearSendSpeed();
}

function clearRecentDownloads(matches) {
  let changed = false;
  for (const [key,entry] of recentDownloads) {
    if (!matches(entry)) continue;
    clearTimeout(entry.timer);
    recentDownloads.delete(key);
    changed = true;
  }
  if (changed) paintReaders();
}

// A direct download can finish before the next paint. Match the relay's
// grace period, without holding the connection or counting it as active.
function rememberDownload({id,sha256,ip,client,node,port,since,mode}) {
  const key = id+'/'+readerKey({ip,client,node});
  clearTimeout(recentDownloads.get(key)?.timer);
  const timer = setTimeout(() => {
    recentDownloads.delete(key);
    paintReaders();
  },1400);
  recentDownloads.set(key,{id,sha256,timer,row:{ip,client,node,since,mode,ports:port ? [port] : [],connections:0}});
}

// Track the lifetime of a direct connection independently of HTTP polling.
function track(command,connection) {
  const transfer = {id:command.id,ip:command.ip,node:command.node,port:command.port,sha256:command.sha256,
    client:command.type==='desktop' ? 'app' : 'web',mode:command.preview ? 'preview' : 'download',close(retain = true) {
    if (!outgoing.delete(transfer)) return;
    clearTimeout(timer);
    if (retain && transfer.since && transfer.ip && transfer.mode==='download') rememberDownload(transfer);
    connection.close();
    paintReaders();
  }};
  let timer;
  function touch(reading = true) {
    if (reading && !transfer.since) { transfer.since = Date.now(); paintReaders(); }
    clearTimeout(timer);
    timer = setTimeout(transfer.close,30000);
  }
  outgoing.add(transfer);
  touch(false);
  return {close:transfer.close,touch};
}

async function serveRequest(control,message) {
  let cmd;
  try { cmd = JSON.parse(message); } catch { return; }
  if (!onDemand || !/^[\w-]{24}$/.test(cmd.request)) return;
  const reply = data => {
    if (control===socket && control.readyState===1) control.send(new Blob([cmd.request,data]));
  };
  const blob = localBlob({...cmd,mine:true,onDemand:true});
  if (!blob || control!==socket) return reply('');
  try {
    if (cmd.type==='read') {
      if (!Number.isSafeInteger(cmd.start) || cmd.start<0 || !Number.isInteger(cmd.length) ||
          cmd.length<1 || cmd.length>webBlock || cmd.start+cmd.length>blob.size) return reply('');
      reply(blob.slice(cmd.start,cmd.start+cmd.length));
      sentBytes(cmd.length);
    } else if (outgoing.size>=32) reply('');
    else if (cmd.type==='desktop') serveDesktop(cmd,blob,reply);
    else if (cmd.type==='offer') reply(await answerPeer(cmd,blob));
    else reply('');
  } catch { reply(''); }
}

function webSocketPrefix() {
  return location.protocol==='https:' ? 'wss://' : 'ws://';
}

function serveDesktop(cmd,blob,reply) {
  if ((cmd.secure===true)!==(location.protocol==='https:') || !/^\d{1,3}(\.\d{1,3}){3}$/.test(cmd.ip) ||
      !Number.isInteger(cmd.port) || cmd.port<1024 || cmd.port>65535 || !/^[0-9a-f]{32}$/.test(cmd.nonce) ||
      !Number.isSafeInteger(cmd.start) || cmd.start<0 || cmd.start>=blob.size) return reply('');
  const peer = new WebSocket(webSocketPrefix()+cmd.ip+':'+cmd.port+'/'+cmd.nonce);
  const {close,touch} = track(cmd,peer);
  let pos = cmd.start;
  peer.onclose = () => { if (pos===cmd.start) reply(''); close(); };
  peer.onmessage = ({data}) => {
    if (data!==cmd.nonce || pos>=blob.size || peer.bufferedAmount>webBlock) return close();
    if (pos===cmd.start) reply('ready');
    touch();
    const part = blob.slice(pos,pos+webBlock);
    peer.send(part);
    sentBytes(part.size);
    pos += part.size;
  };
}

// Exchange a single SDP offer/answer, with LAN candidates only. No public ICE service.
async function description(pc,offer) {
  await pc.setLocalDescription(offer);
  if (pc.iceGatheringState!=='complete') await new Promise(resolve => {
    const timer = setTimeout(resolve,1100);
    pc.onicegatheringstatechange = () => {
      if (pc.iceGatheringState==='complete') { clearTimeout(timer); resolve(); }
    };
  });
  return pc.localDescription.sdp;
}

async function answerPeer(cmd,blob) {
  const pc = new RTCPeerConnection({iceServers:[]});
  const {close,touch} = track(cmd,pc);
  pc.onconnectionstatechange = () => {
    if (['closed','disconnected','failed'].includes(pc.connectionState)) close();
  };
  pc.ondatachannel = ({channel}) => {
    channel.onclose = channel.onerror = close;
    let active = 0;
    channel.onmessage = async ({data}) => {
      try {
        const {index,start,end} = JSON.parse(data);
        if (![index,start,end].every(Number.isSafeInteger) || start<0 || end<=start ||
            end>blob.size || end-start>chunkSize || ++active>4) return close();
        touch();
        const bytes = new Uint8Array(await blob.slice(start,end).arrayBuffer());
        // Keep each SCTP message within 16 KiB, including the range identifier.
        for (let pos=0; pos<bytes.length;) {
          while (channel.readyState==='open' && channel.bufferedAmount>webBlock)
            await new Promise(resolve => setTimeout(resolve,8));
          if (channel.readyState!=='open') return;
          const part = bytes.subarray(pos,pos+16380);
          const frame = new Uint8Array(4+part.length);
          new DataView(frame.buffer).setUint32(0,index);
          frame.set(part,4);
          channel.send(frame);
          sentBytes(part.length);
          pos += part.length;
        }
        --active;
      } catch { close(); }
    };
  };
  try {
    await pc.setRemoteDescription({type:'offer',sdp:cmd.sdp});
    return await description(pc,await pc.createAnswer());
  } catch (error) { close(); throw error; }
}

// One connection per download, shared by its range readers. On failure only
// unfinished ranges fall back to the existing HTTP file service.
function browserDownload(file,signal,meter) {
  const control = new AbortController(), reads = new Map();
  let pc,channel,opening,timeout,seq = 0;
  function close() {
    if (control.signal.aborted) return;
    control.abort();
    signal.removeEventListener('abort',close);
    clearTimeout(timeout);
    pc?.close();
    opening?.(false);
    for (const entry of reads.values()) entry.finish();
    reads.clear();
  }
  signal.addEventListener('abort',close,{once:true});
  async function connectPeer() {
    if (!window.RTCPeerConnection || signal.aborted ||
        (location.protocol==='https:' && file.url && !file.url.startsWith('https://'))) return false;
    pc = new RTCPeerConnection({iceServers:[]});
    channel = pc.createDataChannel('riwo-file');
    channel.binaryType = 'arraybuffer';
    const ready = new Promise(resolve => { opening = resolve; });
    channel.onopen = () => { clearTimeout(timeout); opening(true); };
    channel.onerror = channel.onclose = close;
    channel.onmessage = ({data}) => {
      if (!(data instanceof ArrayBuffer) || data.byteLength<=4) return close();
      const index = new DataView(data).getUint32(0), entry = reads.get(index);
      if (!entry || data.byteLength-4>entry.remaining) return close();
      entry.parts.push(new Uint8Array(data,4));
      entry.progress();
      meter.bytes += data.byteLength-4;
      entry.remaining -= data.byteLength-4;
      if (!entry.remaining) {
        reads.delete(index);
        entry.finish(new Blob(entry.parts));
      }
    };
    timeout = setTimeout(close,4500);
    const sdp = await description(pc,await pc.createOffer());
    const url = file.url ? file.url.replace(/\/get\/[^/]+$/,'/connect/'+file.id) : base+'/connect/'+file.id;
    const res = await fetch(url,{method:'POST',body:JSON.stringify({sdp,sha256:file.sha256,preview:!!file.preview,node:accessNode}),
      credentials:'omit',referrerPolicy:'no-referrer',redirect:'error',signal:control.signal});
    if (!res.ok) throw Error();
    await pc.setRemoteDescription({type:'answer',sdp:await res.text()});
    return ready;
  }
  const ready = connectPeer().catch(() => { close(); return false; });
  return {close,async read(first,last) {
    if (!await ready || channel.readyState!=='open' || control.signal.aborted) return;
    return new Promise(resolve => {
      const index = ++seq;
      let timer;
      function progress() {
        clearTimeout(timer);
        timer = setTimeout(close,10000);
      }
      progress();
      reads.set(index,{parts:[],remaining:last-first+1,progress,finish(blob) { clearTimeout(timer); resolve(blob); }});
      try { channel.send(JSON.stringify({index,start:first,end:last+1})); }
      catch { close(); }
    });
  }};
}

// Persist individual Blobs. Never use a sparse file length as a checkpoint.
const chunkSize = 1024*1024;
const downloads = new Map();
const wakeups = new Set();
function backoff(attempt,signal) {
  return new Promise(resolve => {
    const wake = () => {
      clearTimeout(timer);
      wakeups.delete(wake);
      signal.removeEventListener('abort',wake);
      resolve();
    };
    const timer = setTimeout(wake,Math.min(30000,1000*2**Math.min(5,attempt)));
    wakeups.add(wake);
    signal.addEventListener('abort',wake,{once:true});
    if (signal.aborted) wake();
  });
}
function chunkStore(database,mode,operation) {
  return new Promise((resolve,reject) => {
    const tx = database.transaction('chunks',mode);
    const request = operation(tx.objectStore('chunks'));
    tx.oncomplete = () => resolve(request.result);
    tx.onabort = tx.onerror = () => reject(Error('浏览器存储空间不足，可用原链接下载'));
  });
}
function clearChunks(database,key) {
  if (database) return chunkStore(database,'readwrite',store =>
    store.delete(IDBKeyRange.bound([key,0],[key,Number.MAX_SAFE_INTEGER])));
}

async function confirmVersion(file,signal) {
  const request = new AbortController();
  const abort = () => request.abort();
  signal.addEventListener('abort',abort,{once:true});
  const timer = setTimeout(abort,15000);
  try {
    const response = await fetch(readURL(file),{method:'HEAD',signal:request.signal,cache:'no-store',
      credentials:'omit',referrerPolicy:'no-referrer',redirect:'error'});
    if (response.status>=500 || [408,409,429].includes(response.status)) return false;
    if (response.status!==200 || response.headers.get('X-File-SHA256')!==file.sha256 ||
        Number(response.headers.get('Content-Length'))!==file.size)
      throw Object.assign(Error('文件已更新或分享已失效，请刷新后重试'),{changed:true,permanent:true});
    return true;
  } catch (error) {
    if (error.changed) throw error;
    return false;
  } finally {
    clearTimeout(timer);
    signal.removeEventListener('abort',abort);
  }
}

async function readChunk(file,first,last,signal,meter,mode = '') {
  const request = new AbortController();
  const abort = () => request.abort();
  signal.addEventListener('abort',abort,{once:true});
  let timer;
  const watchdog = () => {
    clearTimeout(timer);
    timer = setTimeout(abort,30000);
  };
  watchdog();
  try {
    const latest = files.find(item => item.host===file.host && item.id===file.id &&
      item.sha256===file.sha256 && item.size===file.size);
    if (latest) file = latest;
    if (location.protocol==='https:' && file.url?.startsWith('http:'))
      throw Object.assign(Error('浏览器限制 HTTPS 页面访问 HTTP 分享'),{permanent:true});
    const response = await fetch(readURL(file,mode),{
      cache:'no-store',credentials:'omit',redirect:'error',referrerPolicy:'no-referrer',
      headers:file.size ? {Range:'bytes='+first+'-'+last} : {},signal:request.signal
    });
    if (response.status>=500 || [408,429].includes(response.status)) throw Error();
    if (response.status===409) throw Error('源文件正在更新');
    if ([404,410,412].includes(response.status)) {
      const reason = response.status===410 ? '源文件已删除或替换' :
        response.status===404 ? '分享已取消或到期' : '文件已更新，下载已停止';
      throw Object.assign(Error(reason),{permanent:true,changed:true});
    }
    const expected = 'bytes '+first+'-'+last+'/'+file.size;
    const digest = response.headers.get('X-File-SHA256');
    if (response.status!==(file.size ? 206 : 200) ||
        (file.size && response.headers.get('Content-Range')!==expected) ||
        Number(response.headers.get('Content-Length'))!==last-first+1 ||
        ((file.versioned || digest) && digest!==file.sha256)) {
      abort();
      throw Object.assign(Error('分享已更改或分片范围无效'),{permanent:true});
    }
    if (!file.size) return new Blob();
    const reader = response.body.getReader(), parts = [];
    let bytes = 0;
    for (;;) {
      watchdog();
      const {done,value} = await reader.read();
      if (done) break;
      bytes += value.length;
      if (bytes>last-first+1) { abort(); throw Error(); }
      meter.bytes += value.length;
      parts.push(value);
    }
    if (bytes!==last-first+1) throw Error();
    return new Blob(parts);
  } finally {
    clearTimeout(timer);
    signal.removeEventListener('abort',abort);
  }
}

let maxTransfers = 3;
const completedDownloads = new Set();
const downloadKey = file => [file.host,file.id,file.sha256,file.size].join('/');
const resumable = file => Number.isSafeInteger(file.size) && file.size>=0 &&
  /^[a-f0-9]{64}$/.test(file.sha256);

function canEnqueue(file) {
  const key = downloadKey(file);
  return !downloads.has(key) && !completedDownloads.has(key);
}

// Map insertion order is FIFO. Only a file occupies a slot, independent of
// the number of range readers it uses. Retrying and paused jobs yield theirs.
function scheduleDownloads() {
  let active = 0, position = 0;
  for (const job of downloads.values()) {
    if (job.running && ++active>maxTransfers) job.yieldSlot();
  }
  for (const job of downloads.values()) {
    if (!job.queued) continue;
    if (active<maxTransfers) {
      ++active;
      job.launch();
    } else job.status.textContent = '排队中 · '+(++position);
  }
  updateBatch();
}

function enqueueFiles(batch,folder) {
  const live = new Set(files.filter(f => !f.mine).map(downloadKey));
  const eligible = batch.filter(file => live.has(downloadKey(file)) && canEnqueue(file));
  const conflicts = eligible.length>1 ? {} : null;
  for (const file of eligible) startDownload(file,true,folder,conflicts);
  selections[1].clear();
  render();
  scheduleDownloads();
}
$('downloadMenu').onclick = event => { if ($('downloadAll').disabled) event.preventDefault(); };
$('downloadAll').onclick = () => enqueueFiles(pendingFiles());
$('downloadTo').onclick = async () => {
  $('downloadMenu').open = false;
  const batch = pendingFiles();
  if (!batch.length) return;
  if (!window.showDirectoryPicker) {
    notice('此浏览器或连接不支持选择文件夹。请在浏览器设置中指定下载位置，再点击下载。');
    return;
  }
  try {
    const folder = await window.showDirectoryPicker({mode:'readwrite'});
    enqueueFiles(batch,folder);
  } catch (error) {
    if (error.name!=='AbortError') notice('无法访问所选目录，请检查浏览器权限。');
  }
};

function chooseConflict(path,canOverwrite,batch) {
  if (batch?.choice && (canOverwrite || batch.choice!=='overwrite')) return batch.choice;
  const dialog = $('nameConflict');
  $('conflictPath').textContent = path;
  $('applyConflict').hidden = !batch;
  $('applyToBatch').checked = false;
  $('overwriteConflict').disabled = !canOverwrite;
  dialog.returnValue = '';
  return new Promise(resolve => {
    $('cancelConflict').onclick = () => dialog.close('cancel');
    $('overwriteConflict').onclick = () => dialog.close('overwrite');
    $('numberConflict').onclick = () => dialog.close('number');
    dialog.onclose = () => {
      const choice = dialog.returnValue;
      if (choice && batch && $('applyToBatch').checked) batch.choice = choice;
      resolve(choice || 'cancel');
    };
    dialog.showModal();
  });
}

async function newFile(folder,name,batch) {
  const safe = name.replace(/[<>:"/\\|?*\x00-\x1f]/g,'_').replace(/[ .]+$/,'') || 'download';
  const dot = safe.lastIndexOf('.');
  const stem = dot>0 ? safe.slice(0,dot) : safe, suffix = safe.slice(stem.length);
  for (let i=0; i<10000; ++i) {
    const next = i ? stem+' ('+i+')'+suffix : safe;
    let existing;
    try { existing = await folder.getFileHandle(next); }
    catch (error) {
      if (error.name==='NotFoundError') return folder.getFileHandle(next,{create:true});
      if (error.name!=='TypeMismatchError') throw error;
    }
    if (i) continue;
    const choice = await chooseConflict(folder.name+'/'+safe,!!existing,batch);
    if (choice==='cancel') return null;
    if (choice==='overwrite' && existing) return existing;
  }
  throw Error('同名文件过多');
}

// Serialize prompts and writes so another download cannot claim the same name mid-save.
let allocation = Promise.resolve();
function saveInFolder(folder,copy,batch) {
  const save = allocation.then(() => writeDownload(folder,copy,batch));
  allocation = save.catch(() => {});
  return save;
}

async function writeDownload(folder,copy,batch) {
  const handle = await newFile(folder,copy.name,batch);
  if (!handle) return null;
  const stream = await handle.createWritable();
  try {
    await stream.write(copy);
    await stream.close();
  } catch (error) {
    try { await stream.abort(); } catch {}
    throw error;
  }
  return handle.name;
}

// One clock for both directions. Only streamed bytes count, never a resume offset.
const meters = new Map();
const uploadSpeed = $('uploadSpeed');
let rateTimer;
function startMeter(label) {
  const meter = {since:performance.now(),bytes:0,rate:0};
  meters.set(label,meter);
  if (meters.size===1) rateTimer = setInterval(() => showRates(true),500);
  showRates();
  return meter;
}
function stopMeter(label) {
  if (!meters.delete(label)) return;
  label.textContent = '';
  if (!meters.size) clearInterval(rateTimer);
  showRates();
}
function showRates(sample = false) {
  const now = performance.now();
  let total = 0, downloading = false;
  for (const [label,meter] of meters) {
    const elapsed = now-meter.since;
    if (sample && elapsed>=250) {
      meter.rate = Math.round(meter.bytes*1000/elapsed);
      meter.bytes = 0;
      meter.since = now;
    }
    const sending = label===uploadSpeed || label===$('sendSpeed');
    label.textContent = (sending ? '↑ ' : '↓ ')+size(meter.rate)+'/s';
    if (!sending) {
      downloading = true;
      total += meter.rate;
    }
  }
  $('totalDownloadSpeed').textContent = downloading ? '↓ '+size(total)+'/s' : '';
}

// A single attempt owns its connection and workers. The job retains the chunks
// across pauses and retries and remains responsible for UI and scheduling.
async function fetchDownloadChunks(file,control,database,cacheKey,chunks,speed,onProgress) {
  const {signal} = control;
  const count = Math.ceil(file.size/chunkSize);
  let meter, direct;
  let cursor = 0, received = 0, retry = false;
  async function worker() {
    while (!signal.aborted && !retry && cursor<count) {
      const index = cursor++, first = index*chunkSize;
      const last = Math.min(first+chunkSize,file.size)-1;
      const id = [cacheKey,index];
      let blob = chunks[index];
      if (!blob && database) blob = await chunkStore(database,'readonly',store => store.get(id));
      if (signal.aborted) return;
      if (blob?.size!==last-first+1) {
        try {
          if (file.onDemand) {
            direct ??= browserDownload(file,signal,meter);
            blob = await direct.read(first,last);
          }
          if (!blob && !signal.aborted) blob = await readChunk(file,first,last,signal,meter);
        } catch (error) {
          if (error.permanent) throw error;
          if (!signal.aborted) retry = true;
          return;
        }
        if (signal.aborted) return;
        if (database) {
          await chunkStore(database,'readwrite',store => store.put(blob,id));
          // Keep a reference to the database-backed Blob instead of retaining
          // every in-memory response buffer until a large download completes.
          blob = await chunkStore(database,'readonly',store => store.get(id)) || blob;
        }
      }
      chunks[index] = blob;
      received += blob.size;
      onProgress(received);
    }
  }
  if (!count) {
    try { await readChunk(file,0,-1,signal,meter); }
    catch (error) { if (error.permanent) throw error; retry = true; }
  }
  meter = startMeter(speed);
  const tasks = Array.from({length:Math.min(3,count)},worker);
  try { await Promise.all(tasks); }
  catch (error) {
    control.abort();
    await Promise.allSettled(tasks);
    throw error;
  } finally {
    direct?.close();
    stopMeter(speed);
  }
  return !retry;
}

function startDownload(file,batch = false,folder = null,conflicts = null) {
  const key = downloadKey(file);
  const cacheKey = file.sha256+'/'+file.size;
  if (downloads.has(key)) return downloads.get(key).toggle.focus();
  const row = node('div','','row'), detail = node('div','','detail');
  const status = node('div'), progress = node('progress');
  const toggle = node('button','暂停'), cancel = node('button','取消');
  progress.max = file.size || 1;
  const speed = node('span','','speed');
  detail.append(node('strong',file.name),progress,status,speed);
  row.append(detail,toggle,cancel);
  $('transfers').append(row);

  const chunks = [];
  let control, database, cancelled = false, complete = false, requeue = false, attempt = 0;
  let finish, paused = false, invalid = '';
  function unavailable() {
    const latest = files.find(f => f.host===file.host && f.id===file.id && f.sha256!==file.sha256);
    status.textContent = invalid;
    toggle.hidden = !latest;
    toggle.textContent = '下载最新版本';
    toggle.setAttribute('data-protection','notice');
    toggle.onclick = () => { if (latest) { stop(); startDownload(latest,false,folder); } };
    cancel.textContent = '关闭';
  }
  const job = {
    row,toggle,cancel,status,queued:false,running:false,saving:false,file,
    invalidate(reason) {
      if (complete || cancelled) return;
      invalid = reason;
      requeue = job.queued = false;
      control?.abort();
      if (!job.running) {
        finish?.();
        chunks.length = 0;
        if (database) clearChunks(database,cacheKey).catch(() => {});
      }
      unavailable();
    },
    get paused() { return paused; },
    get complete() { return complete; },
    change(action) {
      if (job.saving || cancelled || (invalid && action!=='cancel')) return;
      if (action==='cancel') stop(true);
      else if (!complete && !paused && action==='pause') pause(true);
      else if (!complete && paused && !job.running && action==='resume') enqueue(true);
    },
    launch() {
      job.queued = false;
      job.running = true;
      requeue = false;
      status.textContent = '正在下载';
      run();
    },
    yieldSlot() {
      if (!control.signal.aborted && !complete) {
        requeue = true;
        control.abort();
      }
    }
  };
  row.onclick = event => {
    if (tasks.pick(event,key,[...downloads.keys()])) updateTaskBar();
  };
  downloads.set(key,job);
  function enqueue(defer = false) {
    paused = false;
    const pending = new Promise(resolve => { finish = resolve; });
    toggle.textContent = '暂停';
    job.queued = true;
    if (!defer) scheduleDownloads();
    return pending;
  }
  let removing = false;
  async function remove() {
    if (removing) return;
    removing = true;
    try { await clearChunks(database || await db,cacheKey); } catch {}
    downloads.delete(key);
    row.remove();
    updateBatch();
  }
  function pause(defer = false) {
    paused = true;
    requeue = job.queued = false;
    control?.abort();
    if (!job.running) {
      status.textContent = '已暂停';
      toggle.textContent = '继续';
      finish();
      if (!defer) scheduleDownloads();
    }
  }
  function stop(defer = false) {
    cancelled = true;
    pause(defer);
    if (!job.running) remove();
  }
  cancel.onclick = () => stop();
  toggle.onclick = () => paused && !job.running ? enqueue() : pause();
  async function run() {
    control = new AbortController();
    const signal = control.signal;
    try {
      database = await db;
      if (signal.aborted) return;
      const fetched = await fetchDownloadChunks(file,control,database,cacheKey,chunks,speed,received => {
        progress.value = received;
        status.textContent = size(received)+' / '+size(file.size);
      });
      if (signal.aborted) { status.textContent = '已暂停'; return; }
      if (!fetched) {
        job.running = false;
        status.textContent = '等待重连…';
        if (file.url && !resumable(file) && attempt>=2) {
          const original = node('a','原链接下载');
          original.href = readURL(file);
          original.rel = 'noreferrer';
          original.download = file.name;
          status.append(original);
        }
        scheduleDownloads();
        await backoff(attempt++,signal);
        if (!signal.aborted) requeue = true;
        return;
      }
      const copy = new File(chunks,file.name,{type:'application/octet-stream'});
      if (copy.size!==file.size) throw Error('文件长度不匹配');
      // Hash in bounded chunks, including HTTP pages without Web Crypto.
      if (resumable(file)) {
        status.textContent = '正在校验…';
        const digest = await fileDigest(copy,signal);
        if (digest!==file.sha256) {
          chunks.length = 0;
          await clearChunks(database,cacheKey);
          throw Object.assign(Error('校验失败，请重新下载'),{permanent:true});
        }
      }
      if (signal.aborted) { status.textContent = '已暂停'; return; }
      if (file.versioned && !await confirmVersion(files.find(f => downloadKey(f)===key) || file,signal)) {
        if (!signal.aborted) {
          job.running = false;
          status.textContent = '等待重连…';
          scheduleDownloads();
          await backoff(attempt++,signal);
          if (!signal.aborted) requeue = true;
        }
        return;
      }
      if (signal.aborted || invalid) return;
      complete = true;
      completedDownloads.add(key);
      status.textContent = '下载完成';
      toggle.textContent = '保存';
      toggle.onclick = () => {
        if (removing || job.saving) return;
        downloadFile(copy);
        remove();
      };
      cancel.textContent = '关闭';
      if (folder) {
        job.saving = toggle.disabled = cancel.disabled = true;
        status.textContent = '正在保存…';
        try {
          const saved = await saveInFolder(folder,copy,conflicts);
          if (!saved) {
            completedDownloads.delete(key);
            cancelled = true;
            return;
          }
          status.textContent = '已保存至 '+folder.name+'/'+saved;
        } catch {
          status.textContent = '无法写入所选目录，请点击“保存”手动下载。';
        } finally {
          job.saving = toggle.disabled = cancel.disabled = false;
        }
      } else downloadFile(copy);
      chunks.length = 0;
      await clearChunks(database,cacheKey);
    } catch (error) {
      if (error.changed) { invalid = error.message; refresh(); }
      status.textContent = error.message || '下载失败';
      if (!complete && !error.permanent && !invalid && !resumable(file)) {
        const link = node('a','原链接下载');
        link.href = readURL(file);
        link.rel = 'noreferrer';
        link.download = file.name;
        status.append(link);
      }
    } finally {
      // A paused backoff may have already been replaced by a fresh run.
      if (control.signal!==signal || job.queued) return;
      job.running = false;
      if (requeue && !cancelled && !complete) {
        job.queued = true;
      } else {
        if (cancelled) remove();
        else if (invalid) {
          chunks.length = 0;
          await clearChunks(database,cacheKey)?.catch(() => {});
          unavailable();
        } else if (!complete) {
          if (paused) status.textContent = '已暂停';
          paused = true;
          toggle.textContent = '继续';
        }
        finish();
      }
      scheduleDownloads();
    }
  }
  return enqueue(batch);
}

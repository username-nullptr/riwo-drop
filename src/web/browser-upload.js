let enabled = false, busy = false, current = null, uploadControl, resumeUpload;
function continueUpload() {
  resumeUpload?.();
  resumeUpload = null;
  $('pauseUpload').textContent = '暂停';
}
let pausePromise;
$('pauseUpload').onclick = () => {
  if (resumeUpload) return continueUpload();
  pausePromise = new Promise(resolve => { resumeUpload = resolve; });
  $('pauseUpload').textContent = '继续';
  $('percent').textContent = '已暂停';
  current?.abort();
};
function permission(allowed, hint) {
  const waiting = onDemand && allowed && socket?.readyState!==1;
  enabled = allowed && !waiting;
  $('choices').hidden = !enabled || busy;
  $('stop').textContent = onDemand ? '取消添加' : '停止上传';
  $('progress').setAttribute('aria-label',onDemand ? '准备文件进度' : '当前文件上传进度');
  $('hint').textContent = hint || (waiting ? '等待连接，暂时无法添加分享' :
                                  enabled ? onDemand ? '分享期间请保持此页在线' : '选择后同网段设备即可下载'
                                          : '此链接仅支持下载。');
}
function sendPart(file, localId, note, replace, offset, sliced, signal, meter) {
  return new Promise((resolve,reject) => {
    const xhr = current = new XMLHttpRequest();
    const end = sliced ? Math.min(offset+chunkSize,file.size) : file.size;
    xhr.open('POST',base+'/upload?name='+encodeURIComponent(file.name));
    xhr.setRequestHeader('X-Riwo-Client',identity);
    xhr.setRequestHeader('X-Riwo-Item',localId);
    if (sliced) xhr.setRequestHeader('Content-Range','bytes '+offset+'-'+(end-1)+'/'+file.size);
    if (note) xhr.setRequestHeader('X-Riwo-Note','1');
    if (replace) xhr.setRequestHeader('X-Riwo-Replace',replace.sha256);
    const abort = () => xhr.abort();
    signal.addEventListener('abort',abort,{once:true});
    xhr.onloadend = () => signal.removeEventListener('abort',abort);
    let sent = 0;
    xhr.upload.onprogress = event => {
      if (!file.size || event.loaded<=sent) return;
      meter.bytes += event.loaded-sent;
      sent = event.loaded;
      const loaded = offset+event.loaded;
      const percent = Math.floor(loaded*100/file.size);
      $('progress').value = percent;
      if (percent===100) stopMeter(uploadSpeed);
      $('percent').textContent = percent===100 ? '等待电脑确认…' :
        percent+'% · '+size(loaded)+' / '+size(file.size);
    };
    xhr.onload = () => {
      if (xhr.status===201) return resolve({id:xhr.responseText});
      if (xhr.status===202 && sliced && Number(xhr.responseText)===end && end<file.size) {
        meter.bytes += end-offset-sent;
        return resolve({offset:end});
      }
      if ((xhr.status===409 && sliced) || [408,429,502,503,504].includes(xhr.status))
        return reject(Error());
      if (xhr.status===403) permission(false);
      const errors = {
        403:'电脑已关闭上传或链接已过期',
        409:'便签已更改或已取消分享',
        413:'分享项数已满或同时上传的文件过多，请稍后重试',
        507:'电脑保存失败，请检查磁盘空间'
      };
      reject(Object.assign(Error(errors[xhr.status] || '上传失败，请重新选择文件'),{permanent:true}));
    };
    xhr.onerror = xhr.ontimeout = xhr.onabort = () => reject(Error());
    xhr.send(sliced ? file.slice(offset,end) : file);
  });
}
async function uploadStatus(localId,signal) {
  const request = new AbortController();
  const abort = () => request.abort();
  signal.addEventListener('abort',abort,{once:true});
  const timeout = setTimeout(abort,10000);
  try {
    const response = await fetch(base+'/upload',{cache:'no-store',redirect:'error',
      headers:{...headers,'X-Riwo-Item':localId},signal:request.signal});
    if (response.status>=500) throw Error();
    if (!response.ok) throw Object.assign(Error('电脑已关闭上传或链接已过期'),{permanent:true});
    return await response.json();
  } finally {
    clearTimeout(timeout);
    signal.removeEventListener('abort',abort);
  }
}
async function send(file,localId,note,replace) {
  const signal = uploadControl.signal;
  const sliced = !replace && file.size>chunkSize;
  let attempts = 0;
  while (!signal.aborted) {
    try {
      if (resumeUpload) await pausePromise;
      if (signal.aborted) break;
      let offset = 0;
      if (sliced) {
        const progress = await uploadStatus(localId,signal);
        if (progress.id) return progress.id;
        offset = progress.offset;
        if (!Number.isSafeInteger(offset) || offset<0 || offset>=file.size)
          throw Object.assign(Error('上传进度无效'),{permanent:true});
        if (signal.aborted) break;
      }
      if (resumeUpload) continue;
      const meter = startMeter(uploadSpeed);
      try {
        while (!signal.aborted && !resumeUpload) {
          const result = await sendPart(file,localId,note,replace,offset,sliced,signal,meter);
          if (result.id) return result.id;
          offset = result.offset;
          attempts = 0;
        }
      } finally {
        stopMeter(uploadSpeed);
      }
    } catch (error) {
      if (error.permanent) throw error;
      if (signal.aborted) break;
      // The last acknowledgement may have been lost after the write.
      if (resumeUpload) continue;
      $('percent').textContent = '等待重连…';
      await backoff(attempts++,signal);
    }
  }
  throw Error('已停止分享');
}
async function upload(input, restoring = false) {
  const files = Array.from(input.files);
  input.value = '';
  if (busy || !enabled || !files.length) return;
  busy = true;
  uploadControl = new AbortController();
  $('choices').hidden = true;
  $('current').hidden = false;
  $('results').textContent = '';
  updateErrors();
  $('message').textContent = '';
  let delivered = 0, attempted = 0;
  try {
    for (const entry of files) {
      const file = restoring ? entry.blob : entry;
      if (!enabled || uploadControl.signal.aborted) break;
      $('info').textContent = ++attempted+' / '+files.length+' · '+file.name;
      $('progress').value = 0;
      $('percent').textContent = (onDemand ? '正在准备 · ' : '0% · ')+size(file.size);
      try {
        const previous = input.replace && [...shares.values()].find(row =>
          row.host===host && row.id===input.replace.id);
        if (input.replace && !previous) throw Error('找不到本机分享，请刷新后重试。');
        const localId = restoring ? entry.localId : previous?.localId || randomId();
        const note = restoring ? entry.note : input.note;
        const pending = {key:host+'/'+localId, host, localId, blob:file, note};
        if (!onDemand && !restoring && !input.replace) await storeShare(pending);
        let id;
        try {
          if (onDemand) {
            pending.sha256 = restoring && entry.sha256 || await fileDigest(file,uploadControl.signal,true);
            id = await publishFile(pending,input.replace,uploadControl.signal);
          } else id = await send(file, localId, note, input.replace);
        } catch (error) {
          if (!input.replace && (!restoring || !entry.id)) {
            shares.delete(pending.key);
            await storeShare(pending,true);
          }
          throw error;
        }
        const record = {...pending,id};
        shares.set(record.key,record);
        if (onDemand) advertise(id);
        if (!restoring) {
          currentPages[0] = 1;
          selectTab(0);
        }
        if (!restoring || !entry.sha256 || entry.id!==id) await storeShare(record);
        ++delivered;

      } catch (e) {
        reportError(file.name+' · '+e.message);
        if (uploadControl.signal.aborted) break;
      } finally {
        current = null;
      }
    }
  } finally {
    busy = false;
    continueUpload();
    $('current').hidden = true;
    $('choices').hidden = !enabled;
    $('message').textContent = delivered===files.length ? '' : '已分享 '+delivered+' / '+files.length+
      (attempted < files.length ? '，还有 '+(files.length-attempted)+' 个未分享' : '');
    refresh();
  }
  return delivered===files.length;
}
$('note').onclick = () => {
  const value = prompt('新建文字便签');
  if (!value?.trim()) return;
  const name = '便签-'+new Date().toTimeString().slice(0,8).replaceAll(':','')+'.txt';
  upload({files:[new File([value],name,{type:'text/plain'})],note:true});
};
document.addEventListener('dragover',event => event.preventDefault());
document.addEventListener('drop',event => {
  event.preventDefault();
  if (enabled) upload({files:event.dataTransfer.files});
});
$('stop').onclick = () => {
  uploadControl?.abort();
  continueUpload();
};

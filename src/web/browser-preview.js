let previewRequest, previewRender, imageURL, activeImage, activeVideo, checkEditConflict, dirty = false, saving = false;
function mediaStatus(text = '') {
  const status = $('previewMediaStatus');
  status.textContent = text;
  status.hidden = !text;
}
let readerRows = {}, readerSelection, previewFile, mediaSession;
const readerButtons = new Map();
function readerKey(row) {
  return row.node ? row.ip+'/'+row.client+'/'+row.node : row.ip;
}
function readersFor(id) {
  const nodes = new Map();
  for (const entry of recentDownloads.values())
    if (entry.id===id) nodes.set(readerKey(entry.row),{...entry.row});
  for (const row of readerRows[id] || []) nodes.set(readerKey(row),{...row,ports:[...(row.ports || [])]});
  for (const stream of outgoing) {
    if (id!==stream.id || !stream.since || !stream.ip) continue;
    const node = readerKey(stream);
    const row = nodes.get(node) || {ip:stream.ip,mode:stream.mode,client:stream.client,since:stream.since,connections:0,ports:[]};
    if (!row.connections) row.ports = [];
    if (stream.port && !row.ports.includes(stream.port)) row.ports.push(stream.port);
    row.connections++;
    nodes.set(node,row);
  }
  return [...nodes.values()];
}
function accessTitle(count) {
  return count ? count+' 个节点正在访问' : '当前没有节点访问';
}
function setReaderCount(button,id) {
  const count = readersFor(id).length;
  button.hidden = count===0;
  if (!count) return;
  if (!button.children.length)
    button.append(icon('M10.5 7.6l-4 7.8M13.5 7.6l4 7.8M8 18h8M15 5a3 3 0 1 1-6 0 3 3 0 1 1 6 0M8 18a3 3 0 1 1-6 0 3 3 0 1 1 6 0M22 18a3 3 0 1 1-6 0 3 3 0 1 1 6 0'),node('span'));
  button.children[1].textContent = String(count);
  button.title = accessTitle(count);
  button.setAttribute('aria-label',button.title);
}

function paintReaders() {
  for (const [id,button] of readerButtons) setReaderCount(button,id);
  if (previewFile?.mine) setReaderCount($('previewReaders'),previewFile.id);
  if (!$('readerDialog').open || !readerSelection) return;
  const list = $('readerList'), rows = readersFor(readerSelection);
  $('readerTitle').textContent = accessTitle(rows.length);
  list.textContent = '';
  for (const row of rows) {
    const line = node('div');
    const mode = row.mode==='play' ? '播放' : row.mode==='preview' ? '预览' : '下载';
    const detail = [row.client==='app' ? '桌面端' : '网页端',mode,
      row.connections ? row.connections+' 个连接' : '刚刚访问',new Date(row.since).toLocaleTimeString()+' 开始'];
    const address = row.ports.length ? row.ip+':'+row.ports.join(', ') : row.ip;
    line.append(node('strong',address),node('p',detail.join(' · ')));
    list.append(line);
  }
}
function showReaders(id) {
  readerSelection = id;
  $('readerDialog').showModal();
  paintReaders();
}
$('closeReaders').onclick = () => $('readerDialog').close();
function clearPreview() {
  mediaSession = previewFile = null;
  $('previewReaders').hidden = true;
  previewRequest?.abort();
  previewRequest = null;
  previewRender?.abort();
  previewRender = null;
  if (activeImage) {
    activeImage.onload = activeImage.onerror = null;
    activeImage.removeAttribute('src');
    activeImage = null;
  }
  if (activeVideo) {
    const video = activeVideo;
    activeVideo = null;
    $('videoResume').hidden = true;
    $('videoResume').onclick = null;
    video.onerror = null;
    video.pause();
    video.removeAttribute('src');
    video.load();
  }
  previewBody.textContent = '';
  previewBody.className = '';
  mediaStatus();
  previewBody.removeAttribute('aria-busy');
  $('previewRendered').removeAttribute('aria-busy');
  $('previewHint').removeAttribute('aria-busy');
  $('previewHint').textContent = '';
  $('previewFrame').hidden = false;
  $('previewModes').hidden = $('previewRendered').hidden = true;
  $('previewModes').removeAttribute('data-view');
  $('previewRendered').textContent = '';
  $('previewSourceTab').onclick = $('previewRenderedTab').onclick = null;
  dirty = false;
  checkEditConflict = null;
  $('editStar').hidden = true;
  if ($('editConflict').open) $('editConflict').close();
  if ($('editWarning').open) $('editWarning').close();
  $('acceptEditWarning').onclick = null;
  $('reloadEdit').onclick = $('forceEdit').onclick = null;
  $('previewSave').hidden = true;
  $('previewSave').onclick = null;
  previewDialog.onkeydown = null;
  $('previewError').textContent = '';
  $('imageTools').hidden = $('previewCopy').hidden = true;
  $('previewCopy').disabled = false;
  $('previewCopy').onclick = null;
  $('previewPager').hidden = true;
  $('pdfNumber').hidden = true;
  $('pdfNumber').onchange = $('pdfNumber').onkeydown = null;
  $('previewPrevious').onclick = $('previewNext').onclick = null;
  if (imageURL) URL.revokeObjectURL(imageURL);
  imageURL = null;
}
window.addEventListener('beforeunload',event => {
  if (dirty || saving) {
    event.preventDefault();
    event.returnValue = '';
  }
});
function warnEdit(message,action,level,accept) {
  const dialog = $('editWarning'), button = $('acceptEditWarning');
  if (dialog.open) return;
  $('editWarningTitle').textContent = message;
  button.textContent = action;
  button.setAttribute('data-protection',level);
  button.onclick = () => {
    if (!dialog.open) return;
    dialog.close();
    return accept();
  };
  dialog.showModal();
}
$('cancelEditWarning').onclick = () => $('editWarning').close();
function canClose() {
  if (saving) return false;
  if (!dirty) return true;
  warnEdit('放弃未保存的修改？','放弃修改','danger',() => previewDialog.close());
  return false;
}
$('previewClose').onclick = () => { if (canClose()) previewDialog.close(); };
previewDialog.oncancel = event => { if (!canClose()) event.preventDefault(); };
previewDialog.onclose = () => { if (!previewDialog.open) clearPreview(); };

function imageType(data,fileSize = data.length) {
  const header = String.fromCharCode(...data.subarray(0,12));
  if (header.startsWith('\x89PNG\r\n\x1a\n')) return 'image/png';
  if (header.startsWith('\xff\xd8\xff')) return 'image/jpeg';
  if (/^GIF8[79]a/.test(header)) return 'image/gif';
  if (header.startsWith('BM') && data.length>=26 && new DataView(data.buffer).getUint32(2,true)===fileSize)
    return 'image/bmp';
  if (header.startsWith('RIFF') && header.endsWith('WEBP')) return 'image/webp';
  if (header.startsWith('\0\0\x01\0')) return 'image/x-icon';
  if (header.startsWith('II*\0') || header.startsWith('MM\0*')) return 'image/tiff';
  return '';
}

function canCopyImage(file) {
  return file.imageNote && file.imageFile && navigator.clipboard?.write && window.ClipboardItem;
}

async function copyContent(button,content,label = button,image = false) {
  const preview = button===$('previewCopy') && previewRequest;
  button.disabled = true;
  try {
    if (image) {
      await navigator.clipboard.write([new ClipboardItem({'image/png':content.then(data => {
        if (imageType(data)!=='image/png') throw Error();
        return new Blob([data],{type:'image/png'});
      })})]);
    } else if (typeof content!=='string' && navigator.clipboard?.write && window.ClipboardItem) {
      // Begin clipboard access in the click handler, even while the file is loading.
      await navigator.clipboard.write([new ClipboardItem({'text/plain':content.then(value =>
        new Blob([value],{type:'text/plain'}))})]);
    } else if (navigator.clipboard?.writeText) await navigator.clipboard.writeText(await content);
    else {
      // LAN pages commonly use plain HTTP. Keep the selection inside the modal.
      const field = node('textarea');
      field.value = await content;
      field.readOnly = true;
      field.style.cssText = 'position:fixed;left:0;top:0;opacity:0';
      (previewDialog.open ? previewDialog : document.body).append(field);
      try {
        field.select();
        if (!document.execCommand('copy')) throw Error();
      } finally { field.remove(); button.focus(); }
    }
    if (preview && previewRequest!==preview) return;
    label.textContent = '已复制';
  } catch {
    if (preview && previewRequest!==preview) return;
    label.textContent = '复制失败';
  }
  button.setAttribute('data-feedback',label.textContent);
  button.disabled = false;
  setTimeout(() => {
    if (preview && previewRequest!==preview) return;
    label.textContent = button.title;
    button.setAttribute('data-feedback','');
  },1500);
}

function previewImage(picture,signal) {
  const view = previewBody;
  view.className = 'image';
  $('imageTools').hidden = false;
  const width = picture.naturalWidth || picture.width, height = picture.naturalHeight || picture.height;
  let scale, drag, pannable;
  function resize(next) {
    scale = next;
    picture.style.width = Math.max(1,Math.round(width*scale))+'px';
    picture.style.height = Math.max(1,Math.round(height*scale))+'px';
    pannable = Math.round(width*scale)>view.clientWidth || Math.round(height*scale)>view.clientHeight;
    picture.className = pannable ? 'pannable' : '';
    picture.style.touchAction = pannable && hasTouchScreen() ? 'none' : '';
    $('imageScale').textContent = Math.round(scale*100)+'%';
  }
  function fit() {
    resize(Math.min(view.offsetWidth/width,view.offsetHeight/height,1));
    view.scrollLeft = view.scrollTop = 0;
  }
  function zoom(steps,x,y) {
    const before = picture.getBoundingClientRect();
    const u = (x-before.left)/before.width, v = (y-before.top)/before.height;
    const minScale = Math.min(.1,view.offsetWidth/width,view.offsetHeight/height);
    resize(Math.min(16,Math.max(minScale,scale*Math.pow(1.2,steps))));
    const after = picture.getBoundingClientRect();
    view.scrollLeft += after.left+u*after.width-x;
    view.scrollTop += after.top+v*after.height-y;
  }
  function step(steps) {
    const rect = view.getBoundingClientRect();
    zoom(steps,rect.left+view.clientWidth/2,rect.top+view.clientHeight/2);
  }
  $('zoomIn').addEventListener('click',() => step(1),{signal});
  $('zoomOut').addEventListener('click',() => step(-1),{signal});
  $('zoomFit').addEventListener('click',fit,{signal});
  view.addEventListener('wheel',event => {
    if (!event.ctrlKey) return;
    event.preventDefault();
    const unit = event.deltaMode===1 ? 3 : event.deltaMode===2 ? 1 : 100;
    zoom(-event.deltaY/unit,event.clientX,event.clientY);
  },{passive:false,signal});
  picture.draggable = false;
  picture.onpointerdown = event => {
    if (!pannable || drag || event.button!==0 || event.isPrimary===false) return;
    if (event.pointerType==='touch' && !hasTouchScreen()) return;
    picture.setPointerCapture(event.pointerId);
    drag = {id:event.pointerId,x:view.scrollLeft+event.clientX,y:view.scrollTop+event.clientY};
  };
  picture.onpointermove = event => {
    if (drag?.id!==event.pointerId) return;
    view.scrollLeft = drag.x-event.clientX;
    view.scrollTop = drag.y-event.clientY;
  };
  picture.onpointerup = picture.onpointercancel = picture.onlostpointercapture = event => {
    if (event.pointerId===drag?.id) drag = null;
  };
  window.addEventListener('resize',fit,{signal});
  fit();
}

async function readForCopy(file,signal) {
  const request = new AbortController();
  const cancel = () => request.abort();
  signal?.addEventListener('abort',cancel,{once:true});
  try {
    const data = await readFile(file,request);
    return await previewJob({type:'copy',data},request.signal);
  } finally {
    signal?.removeEventListener('abort',cancel);
  }
}

async function readFile(file,request = new AbortController()) {
  let timeout;
  function progress() {
    clearTimeout(timeout);
    timeout = setTimeout(() => request.abort('timeout'),30000);
  }
  progress();
  let stop;
  try {
    const cancelled = new Promise((_,reject) => {
      stop = () => reject(new Error());
      request.signal.addEventListener('abort',stop,{once:true});
    });
    return await Promise.race([readPreviewBytes(file,request,progress),cancelled]);
  } finally {
    clearTimeout(timeout);
    request.signal.removeEventListener('abort',stop);
  }
}

function readURL(file,mode = '') {
  if (location.protocol==='https:' && file.url && !file.url.startsWith('https://'))
    throw Object.assign(Error('已阻止未加密的分享链接'),{permanent:true});
  const url = file.url || base+'/get/'+file.id;
  if (mode==='view') return url+'/view?v='+file.sha256+'&node='+accessNode;
  const query = [];
  if (mode==='play' || (mode && resumable(file))) query.push(mode+'=1');
  if (resumable(file)) query.push('v='+file.sha256);
  if (file.versioned) query.push('node='+accessNode);
  return url+(query.length ? '?'+query.join('&') : '');
}

// Keep one cancellable response open even after the last file range finishes.
// A lost connection can be retried without reloading the preview itself.
async function keepPreviewOpen(file,signal) {
  if (file.mine || !file.versioned || !resumable(file)) return;
  let attempt = 0;
  while (!signal.aborted) {
    try {
      const response = await fetch(readURL(file,'view'),{
        credentials:'omit',referrerPolicy:'no-referrer',redirect:'error',cache:'no-store',signal
      });
      if (response.status===409 || response.status>=500) throw Error();
      if (!response.ok) return;
      const reader = response.body.getReader();
      while (!(await reader.read()).done) attempt = 0;
    } catch {
      if (signal.aborted) return;
    }
    await backoff(attempt++,signal);
  }
}

async function readPreviewBytes(file,request,progress) {
  if (!Number.isSafeInteger(file.size) || file.size<0)
    throw new RangeError();
  const local = localBlob(file);
  if (local) return new Uint8Array(await local.arrayBuffer());
  if (file.onDemand && file.size) {
    const meter = {count:0,get bytes() { return this.count; },set bytes(n) { this.count=n; progress(); }};
    const signal = request.signal;
    const direct = browserDownload({...file,preview:true},signal,meter);
    try {
      const data = new Uint8Array(file.size);
      for (let start=0; start<file.size; start+=chunkSize) {
        const last = Math.min(file.size,start+chunkSize)-1;
        const part = await direct.read(start,last);
        if (signal.aborted) throw Error();
        const blob = part || await readChunk(file,start,last,signal,meter,'preview');
        data.set(new Uint8Array(await blob.arrayBuffer()),start);
      }
      return data;
    } finally { direct.close(); }
  }
  // Peers receive neither the browser's owner ID nor the sharing page URL.
  const res = await fetch(readURL(file,'preview'),{
    credentials:'omit',referrerPolicy:'no-referrer',redirect:'error',cache:'no-store',signal:request.signal
  });
  const digest = res.headers.get('X-File-SHA256');
  if (res.status!==200 || Number(res.headers.get('Content-Length'))!==file.size ||
      ((file.versioned || digest) && digest!==file.sha256)) throw Error();
  const data = new Uint8Array(file.size);
  const reader = res.body.getReader();
  let offset = 0;
  for (;;) {
    const {value,done} = await reader.read();
    if (done) break;
    progress();
    if (offset+value.length>data.length) throw Error();
    data.set(value,offset);
    offset += value.length;
  }
  if (offset!==data.length || request.signal.aborted) throw Error();
  return data;
}

function decodeText(data,encoding,continuation = false) {
  encoding ||= data[0]===255 && data[1]===254 ? 'utf-16le' :
                   data[0]===254 && data[1]===255 ? 'utf-16be' : 'utf-8';
  const text = new TextDecoder(encoding,{fatal:true,ignoreBOM:continuation}).decode(data);
  if (/[\x00-\x08\x0e-\x1f\x7f-\x84\x86-\x9f]/.test(text)) throw Error();
  return text;
}

function downloadFile(file) {
  const link = node('a');
  link.href = URL.createObjectURL(file);
  link.download = file.name;
  link.click();
  setTimeout(() => URL.revokeObjectURL(link.href),60000);
}

async function saveNoteAs(file) {
  const name = prompt('另存为',file.name)?.trim();
  if (!name) return;
  try {
    const copy = new File([await readFile(file)],name,{type:'text/plain'});
    downloadFile(copy);
  } catch { notice('另存失败，请刷新后重试。'); }
}

function encodeEdit(value,original,prefix) {
  if (value!==original) value = withEndings(value,original);
  const le = prefix[0]===255 && prefix[1]===254;
  if (le || (prefix[0]===254 && prefix[1]===255)) {
    const bytes = new DataView(new ArrayBuffer(2+value.length*2));
    bytes.setUint16(0,0xfeff,le);
    for (let i=0;i<value.length;i++) bytes.setUint16(2+i*2,value.charCodeAt(i),le);
    return bytes;
  }
  return prefix[0]===239 && prefix[1]===187 && prefix[2]===191 ? '\ufeff'+value : value;
}

function editText(file,text,offsets,prefix) {
  const editor = node('textarea');
  editor.id = 'noteEditor';
  editor.wrap = 'off';
  previewBody.className = 'editing';
  const language = !file.note && codeType(file.name);
  const overlay = language && node('pre');
  if (overlay) {
    previewBody.className += ' code';
    editor.spellcheck = false;
    editor.setAttribute('autocapitalize','off');
    editor.setAttribute('autocorrect','off');
    overlay.setAttribute('aria-hidden','true');
    previewBody.append(overlay);
    editor.onscroll = () => {
      overlay.scrollLeft = editor.scrollLeft;
      overlay.scrollTop = editor.scrollTop;
    };
  }
  function highlight() {
    if (!overlay) return;
    paintCode(overlay,editor.value+'\n',language);
    editor.onscroll();
  }
  const edits = new Map();
  const tabular = !file.note && /\.(csv|tsv)$/i.test(file.name);
  const original = i => source.slice(offsets[i],offsets[i+1]);
  const normalize = value => value.replace(/\r\n?/g,'\n');
  let page = 0, paged, source = text, grid, sourceDirty = false, updatePager;
  function load() {
    paged = source.length>128*1024 || offsets.length>6;
    edits.clear();
    updatePager = previewPager(paged ? offsets.length-1 : 1,index => {
      page = index;
      editor.value = paged ? edits.get(page) ?? original(page) : source;
      editor.scrollLeft = editor.scrollTop = 0;
      highlight();
    });
  }
  function sourceValue() {
    if (!paged) return editor.value;
    return offsets.slice(0,-1).map((_,i) => edits.get(i) ?? original(i)).join('');
  }
  function value() {
    if (grid) return tableText(grid);
    return tabular ? withEndings(sourceValue(),source) : sourceValue();
  }
  editor.setAttribute('aria-label',file.note ? '编辑便签' : '编辑文本');
  previewBody.append(editor);
  load();
  const save = $('previewSave'), copy = $('previewCopy');
  copy.hidden = save.hidden = false;
  copy.textContent = copy.title = '复制全文';
  copy.onclick = () => copyContent(copy,value());
  const localOnly = !enabled;
  save.textContent = localOnly ? '另存为' : file.note ? '保存' : '保存到分享';
  if (!file.note && !localOnly) $('previewError').textContent = '仅更新网页中的分享副本，设备上的原文件保持不变。';
  save.disabled = true;
  const dialog = $('editConflict');
  const currentShare = () => files.find(f => f.mine && f.host===file.host && f.id===file.id);
  checkEditConflict = () => {
    if (!dirty || saving || localOnly || !previewDialog.open) return false;
    if ($('editWarning').open) return true;
    const latest = currentShare();
    if (!latest || latest.sha256===file.sha256) return false;
    if (dialog.open) return true;
    $('reloadEdit').onclick = () => {
      dialog.close();
      return showPreview(latest);
    };
    $('forceEdit').onclick = () => {
      dialog.close();
      return saveVersion(latest);
    };
    dialog.showModal();
    return true;
  };
  editor.oninput = () => {
    if (paged) {
      const source = original(page);
      if (editor.value===source || editor.value===source.replace(/\r\n?/g,'\n')) edits.delete(page);
      else edits.set(page,editor.value);
    }
    highlight();
    sourceDirty = paged && source===text ? edits.size>0 : normalize(sourceValue())!==normalize(text);
    changed();
  };
  function changed() {
    dirty = sourceDirty || !!grid?.changes;
    $('editStar').hidden = !dirty;
    save.disabled = !dirty || (!!file.note && !paged && !editor.value.trim());
    checkEditConflict();
  }
  save.onclick = () => { if (!checkEditConflict()) return saveVersion(file); };
  async function saveVersion(version,confirmed = false) {
    if (saving || save.disabled) return;
    const reading = readersFor(file.id).filter(row => row.connections).length;
    if (!localOnly && reading && !confirmed) {
      const level = version.sha256===file.sha256 ? 'warning' : 'danger';
      warnEdit(accessTitle(reading)+'。保存会中断访问，是否继续？','继续保存',level,() => {
        // The live listing can change while a non-blocking dialog is open.
        const latest = currentShare();
        if (!latest) {
          $('previewError').textContent = '分享已失效，未保存修改。请先复制草稿。';
          return;
        }
        if (latest.sha256!==version.sha256 && checkEditConflict()) return;
        return saveVersion(version,true);
      });
      return;
    }
    saving = save.disabled = editor.readOnly = true;
    $('previewRendered').inert = true;
    try {
      const contents = value();
      if (file.note && !contents.trim()) return;
      const updated = new File([encodeEdit(contents,tabular ? contents : text,prefix)],file.name,{type:'text/plain'});
      if (localOnly) downloadFile(updated);
      else if (!await upload({files:[updated],note:!!file.note,replace:version})) throw Error();
      dirty = false;
      previewDialog.close();
    } catch { $('previewError').textContent = '未能保存，请复制内容后刷新重试。'; }
    finally {
      saving = save.disabled = editor.readOnly = false;
      $('previewRendered').inert = false;
      checkEditConflict?.();
    }
  }
  previewDialog.onkeydown = event => {
    if ((event.ctrlKey || event.metaKey) && event.key==='s') {
      event.preventDefault();
      save.onclick();
    }
  };
  previewViews(file,value,mode => updatePager(mode),null,{
    changed,
    enter(table) { grid = table; },
    leave() {
      if (!grid) return;
      const previous = grid;
      grid = null;
      if (previous.changes) {
        source = tableText(previous);
        offsets = pageOffsets(source);
        load();
        sourceDirty = normalize(source)!==normalize(text);
        changed();
      }
    }
  });
}

function isVideo(file) {
  return !file.note && !file.textFile && !file.imageFile &&
    (file.videoType ?? /\.(mp4|m4v|mov|3gp|webm|mkv|avi|wmv|flv|ogv|mpg|mpeg|ts|mts|m2ts)$/i.test(file.name));
}

function isAudio(file) {
  return !file.note && !file.textFile && !file.imageFile && !file.pdfFile && !file.videoType &&
    (file.audioType ?? /\.(mp3|wav|flac|m4[ab]|aac|ogg|oga|opus)$/i.test(file.name));
}

function isPdf(file) {
  return !file.note && !file.textFile && !file.imageFile && !file.videoType && !file.audioType &&
    (file.pdfFile ?? /\.pdf$/i.test(file.name));
}

function suspendPlayback(reason,latest) {
  if (!mediaSession) return;
  const session = mediaSession;
  if (activeVideo) {
    session.position = activeVideo.currentTime || session.position || 0;
    session.paused = !!activeVideo.paused;
  }
  clearPreview();
  mediaSession = session;
  session.reason = reason;
  const messages = {offline:'连接中断，等待重新连接…',updated:'文件已更新，当前播放已停止',
    expired:'分享已到期或链接已失效',deleted:'源文件已删除',replaced:'源文件已替换',revoked:'分享已取消'};
  $('previewError').textContent = messages[reason] || messages.revoked;
  if (latest) {
    const open = node('button','打开最新版本');
    open.setAttribute('data-protection','notice');
    open.onclick = () => showPreview(latest);
    previewBody.append(open);
  }
}

function previewVideo(file,audio = false,resumeAt = 0,paused = false) {
  mediaSession = {file,position:resumeAt};
  const request = previewRequest = new AbortController();
  keepPreviewOpen(file,request.signal);
  const video = activeVideo = node(audio ? 'audio' : 'video');
  const resume = $('videoResume');
  video.controls = video.playsInline = true;
  video.preload = 'metadata';
  const buffering = () => {
    if (activeVideo!==video || video.error) return;
    resume.hidden = true;
    mediaStatus('正在缓冲…');
  };
  const ready = () => {
    if (activeVideo!==video) return;
    mediaStatus();
    resume.hidden = audio || !video.paused || video.ended || video.seeking || video.error || video.readyState<2;
  };
  video.onplay = () => { if (activeVideo===video) resume.hidden = true; };
  video.onwaiting = video.onseeking = buffering;
  video.oncanplay = video.onended = video.onpause = ready;
  if (resumeAt) video.onloadedmetadata = () => {
    if (activeVideo===video) video.currentTime = Math.min(video.duration || resumeAt,resumeAt);
  };
  video.onseeked = () => { if (video.paused || video.readyState>=3) ready(); };
  video.onplaying = () => {
    if (activeVideo!==video) return;
    ready();
    $('previewError').textContent = '';
  };
  buffering();
  video.crossOrigin = 'anonymous';
  video.setAttribute('aria-label',file.name);
  video.onerror = () => {
    if (activeVideo!==video) return;
    request.abort();
    mediaStatus();
    resume.hidden = true;
    if (video.error?.code===2) { suspendPlayback('offline'); refresh(); return; }
    $('previewError').textContent = '无法播放，请检查分享是否有效或浏览器是否支持该格式。';
  };
  // Let the browser stream and seek with Range requests, including large files.
  previewBody.className = audio ? 'audio' : 'video';
  if (audio) previewBody.append(node('div','♫','cover'),node('strong',file.name.replace(/\.[^.]+$/,'')));
  previewBody.append(video);
  const local = localBlob(file);
  video.src = local ? (imageURL = URL.createObjectURL(local)) : readURL(file,'play');
  const play = () => video.play().catch(error => {
    if (activeVideo!==video) return;
    ready();
    if (error.name==='AbortError') return;
    if (error.name==='NotAllowedError') {
      $('previewError').textContent = '请点击播放按钮开始播放。';
    } else video.onerror();
  });
  if (audio) return paused ? ready() : play();
  resume.onclick = play;
  video.onclick = event => event.preventDefault();
  video.ondblclick = event => {
    event.preventDefault();
    if (activeVideo!==video || video.error) return;
    if (video.paused) return play();
    video.pause();
  };
  return paused ? ready() : play();
}

async function showPreview(file) {
  clearPreview();
  previewFile = file;
  $('previewReaders').onclick = () => showReaders(file.id);
  paintReaders();
  $('previewTitle').textContent = file.name;
  $('previewOrigin').textContent = localBlob(file) ? '本机分享' : '远程文件 · 网络访问';
  if (!previewDialog.open) previewDialog.showModal();
  if (isAudio(file)) return previewVideo(file,true);
  if (isVideo(file)) return previewVideo(file);
  const message = (text,busy = false) => {
    previewBody.textContent = text;
    previewBody.setAttribute('aria-busy',String(busy));
  };
  message('正在加载…',true);
  const request = previewRequest = new AbortController();
  keepPreviewOpen(file,request.signal);
  const slow = setTimeout(() => {
    if (previewRequest===request) message('读取较慢，可随时关闭预览',true);
  },1500);
  try {
    if (!Number.isSafeInteger(file.size) || file.size<0) throw Error();
    const pdf = isPdf(file);
    const editable = file.mine && (file.textFile || file.note);
    const large = file.size>131072 || (file.size>16384 && file.textFile && !localBlob(file));
    const tiff = file.imageFile!==false && /\.tiff?$/i.test(file.name) && !file.textFile;
    const streamImage = large && !tiff && !pdf && (file.imageFile ?? /\.(png|jpe?g|gif|bmp|webp|ico)$/i.test(file.name));
    if (large && !streamImage && !pdf && !tiff && !editable)
      return await previewStream(file,request,() => { clearTimeout(slow); message(''); });
    const data = streamImage ? null : await readFile(file,request);
    if (previewRequest!==request || request.signal.aborted) return;
    clearTimeout(slow);
    const type = data && imageType(data);
    if (pdf || type==='image/tiff') {
      message('');
      mediaStatus('正在渲染…');
      try {
        if (pdf) await previewPdf(data,request.signal);
        else await previewTiff(data,request.signal);
      } catch {
        if (previewRequest===request) {
          request.abort();
          message('文件损坏、已加密或格式不受支持');
        }
      } finally {
        if (previewRequest===request) mediaStatus();
      }
      return;
    }
    if (type || streamImage) {
      message('');
      previewBody.className = 'image-pending';
      mediaStatus('正在加载完整图片…');
      const picture = activeImage = node('img');
      picture.alt = file.name;
      picture.decoding = 'async';
      picture.referrerPolicy = 'no-referrer';
      picture.crossOrigin = 'anonymous';
      picture.onload = () => {
        if (request.signal.aborted) return;
        mediaStatus();
        previewImage(picture,request.signal);
        if (canCopyImage(file)) {
          const copy = $('previewCopy');
          copy.hidden = false;
          copy.textContent = copy.title = '复制图片';
          copy.onclick = () => copyContent(copy,data ? Promise.resolve(data) : readFile(file),copy,true);
        }
      };
      picture.onerror = () => {
        if (previewRequest===request) {
          request.abort();
          mediaStatus();
          previewBody.className = '';
          message('图片损坏或格式不受支持');
        }
      };
      const blob = data ? new Blob([data],{type}) : localBlob(file);
      picture.src = blob ? (imageURL = URL.createObjectURL(blob)) : readURL(file,'preview');
      previewBody.append(picture);
      return;
    }
    let text, offsets;
    const prefix = data.slice(0,3);
    try {
      const job = {type:'text',data};
      ({text,offsets} = data.length>65536 ? await previewJob(job,request.signal) : preparePreview(job));
    } catch {
      request.abort();
      if (previewRequest===request) message('文件损坏或格式不受支持');
      return;
    }
    if (previewRequest!==request || request.signal.aborted) return;
    message('');
    if (editable) return editText(file,text,offsets,prefix);
    if (!text) return message('空文件');
    previewText(text,file,offsets);
  } catch (error) {
    request.abort();
    if (previewRequest===request) message(request.signal.reason==='timeout' ? '读取超时，请稍后重试' :
      '无法读取文件，文件可能已更改或分享已失效');
  } finally { clearTimeout(slow); }
}

function previewActions(file) {
  const menu = node('details','','actions'), toggle = node('summary','•••');
  toggle.setAttribute('aria-label','更多操作');
  const view = node('button','在线查看');
  view.onclick = () => {
    menu.open = false;
    return showPreview(file);
  };
  menu.append(toggle,view);
  menu.ontoggle = () => {
    if (!menu.open) return;
    const rect = toggle.getBoundingClientRect();
    const height = (menu.children.length-1)*44+8;
    menu.setAttribute('data-above',String(rect.bottom+height>window.innerHeight && rect.top>=height));
  };
  if (file.note && file.mine) {
    const save = node('button','另存为');
    save.onclick = () => { menu.open = false; return saveNoteAs(file); };
    menu.append(save);
  }
  return menu;
}

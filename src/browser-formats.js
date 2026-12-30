// The receiver loads decoders only from its own host, never from a peer's file URL.
async function previewPdf(data,signal) {
  const pdf = await import(base+'/preview/pdf.min.mjs');
  if (signal.aborted) return;
  pdf.GlobalWorkerOptions.workerSrc = base+'/preview/pdf.worker.min.mjs';
  const task = pdf.getDocument({data,isEvalSupported:false,useWasm:false,useWorkerFetch:false,
    maxImageSize:32*1024*1024,stopAtErrors:false});
  let rendering, pageEvents;
  signal.addEventListener('abort',() => {
    rendering?.cancel();
    pageEvents?.abort();
    task.destroy().catch(() => {});
  },{once:true});
  const doc = await task.promise;
  if (!signal.aborted) await pdfPages(doc,signal,task => { rendering = task; },
    events => { pageEvents?.abort(); pageEvents = events; });
}

async function pdfPages(doc,signal,setRender,setEvents) {
  const previous = $('previewPrevious'), next = $('previewNext'), number = $('pdfNumber');
  let current = 0, busy = false;
  async function show(index) {
    if (busy || signal.aborted || index<1 || index>doc.numPages || index===current) return;
    busy = number.disabled = previous.disabled = next.disabled = true;
    $('previewError').textContent = '';
    mediaStatus('正在渲染…');
    let page;
    try {
      page = await doc.getPage(index);
      if (signal.aborted) return;
      const unit = page.getViewport({scale:1});
      const viewport = page.getViewport({scale:2560/Math.max(unit.width,unit.height)});
      const canvas = node('canvas');
      canvas.width = Math.max(1,Math.round(viewport.width));
      canvas.height = Math.max(1,Math.round(viewport.height));
      const task = page.render({canvas,canvasContext:canvas.getContext('2d'),viewport});
      setRender(task);
      await task.promise;
      if (signal.aborted) return;
      current = index;
      const events = new AbortController();
      setEvents(events);
      previewBody.textContent = '';
      previewBody.append(canvas);
      $('previewPager').hidden = number.hidden = doc.numPages<=1;
      $('previewPage').textContent = '/ '+doc.numPages;
      previewImage(canvas,events.signal);
    } catch {
      if (!current) throw Error();
      if (!signal.aborted) $('previewError').textContent = '页面读取失败，可再次翻页重试';
    } finally {
      setRender(null);
      page?.cleanup();
      busy = false;
      if (!signal.aborted) {
        mediaStatus();
        number.value = current;
        number.disabled = false;
        previous.disabled = current<=1;
        next.disabled = current>=doc.numPages;
      }
    }
  }
  previous.onclick = () => show(current-1);
  next.onclick = () => show(current+1);
  number.max = doc.numPages;
  number.onchange = () => {
    const index = Number(number.value);
    number.value = current;
    if (Number.isInteger(index)) return show(index);
  };
  number.onkeydown = event => { if (event.key==='Enter') number.blur(); };
  await show(1);
}

// Decode only the first TIFF image. Keep expensive decompression off the UI thread.
function tiffPixels(decode,bytes) {
  const [meta] = decode(bytes,{pages:[0],ignoreImageData:true});
  const {width,height,components,bitsPerSample:bits,type} = meta;
  if (!(width>0 && height>0 && width<=16384 && height<=16384 && width*height<=16*1024*1024) ||
      ![1,8,16,32].includes(bits) || !(type===2 ? [3,4] : [1,2]).includes(components) ||
      ![0,1,2].includes(type)) throw RangeError();
  const [{data}] = decode(bytes,{pages:[0]});
  const rgba = new Uint8ClampedArray(width*height*4);
  const factor = bits===32 ? 255 : 255/(2**bits-1);
  for (let i=0,p=0; i<rgba.length; i+=4,p+=components) {
    rgba[i] = data[p]*factor;
    rgba[i+1] = type===2 ? data[p+1]*factor : rgba[i];
    rgba[i+2] = type===2 ? data[p+2]*factor : rgba[i];
    rgba[i+3] = components%2 ? 255 : data[p+components-1]*factor;
  }
  return {width,height,rgba};
}

async function previewTiff(bytes,signal) {
  const module = new URL(base+'/preview/tiff.min.mjs',location.href).href;
  const code = 'import {decode} from '+JSON.stringify(module)+';\n'+tiffPixels.toString()+
    '\nself.onmessage=({data})=>{const result=tiffPixels(decode,data);postMessage(result,[result.rgba.buffer]);};';
  const url = URL.createObjectURL(new Blob([code],{type:'text/javascript'}));
  let worker, timer, stop;
  try {
    worker = new Worker(url,{type:'module'});
    const {width,height,rgba} = await new Promise((resolve,reject) => {
      stop = () => reject(Error());
      signal.addEventListener('abort',stop,{once:true});
      timer = setTimeout(stop,30000);
      worker.onmessage = event => resolve(event.data);
      worker.onerror = stop;
      worker.postMessage(bytes,[bytes.buffer]);
    });
    if (signal.aborted) return;
    const canvas = node('canvas');
    canvas.width = width;
    canvas.height = height;
    canvas.getContext('2d').putImageData(new ImageData(rgba,width,height),0,0);
    previewBody.append(canvas);
    previewImage(canvas,signal);
  } finally {
    clearTimeout(timer);
    if (stop) signal.removeEventListener('abort',stop);
    worker?.terminate();
    URL.revokeObjectURL(url);
  }
}

function markupType(name) {
  if (/\.(md|markdown|mdown|mkd)$/i.test(name)) return 'markdown';
  if (/\.(html?|xhtml)$/i.test(name)) return 'html';
  if (/\.svg$/i.test(name)) return 'svg';
  const data = /\.(csv|tsv)$/i.exec(name);
  if (data) return data[1].toLowerCase();
  return '';
}

function pageOffsets(text) {
  const offsets = [0];
  let lines = 0, run = 0, start = 0;
  for (let i=0; i<text.length; ++i) {
    const ch = text.charCodeAt(i);
    if (ch===10 || ch===13 || ch===8232 || ch===8233) {
      if (ch===13 && text.charCodeAt(i+1)===10) ++i;
      ++lines;
      run = 0;
    } else ++run;
    if (i+1-start>=65536 || lines>=2048 || run>=16384) {
      if (ch>=0xd800 && ch<=0xdbff) ++i;
      offsets.push(start=i+1);
      lines = run = 0;
    }
  }
  if (start!==text.length) offsets.push(text.length);
  return offsets;
}

// This code also runs in a dedicated worker. Shared file content only travels
// through postMessage, never through the worker's script source.
function preparePreview({type,data,text,encoding,partial,continuation,format}) {
  if (type==='copy') return decodeText(data);
  if (type==='grid') return parseTable(text,format);
  if (type==='csv' || type==='tsv') return structuredPreview(data ? decodeText(data) : text,type);
  if (type==='svg' && data) text = decodeText(data);
  if (type==='text') {
    encoding ||= data[0]===255 && data[1]===254 ? 'utf-16le' :
                 data[0]===254 && data[1]===255 ? 'utf-16be' : 'utf-8';
    let consumed = data.length;
    if (partial) {
      if (encoding==='utf-8') {
        let start = consumed-1;
        while (start>0 && (data[start]&192)===128) --start;
        const c = data[start];
        if (consumed-start<(c>=240 ? 4 : c>=224 ? 3 : c>=192 ? 2 : 1)) consumed = start;
        const newline = data.lastIndexOf(10,consumed-1);
        if (newline>consumed*.75) consumed = newline+1;
        if (data[consumed-1]===13) --consumed;
      } else {
        const view = new DataView(data.buffer,data.byteOffset);
        const last = () => view.getUint16(consumed-2,encoding==='utf-16le');
        if (last()>=0xd800 && last()<=0xdbff) consumed -= 2;
        if (last()===13) consumed -= 2;
      }
    }
    text = decodeText(data.subarray(0,consumed),encoding,continuation);
    const offsets = pageOffsets(text);
    return {text,offsets,encoding,consumed};
  }
  const body = type==='markdown' ? marked.parse(text) : text;
  if (type==='html' && /\b(?:rowspan|colspan)\s*=\s*["']?\s*\d{3,}/i.test(body)) throw RangeError();
  let depth=0;
  for (const match of body.matchAll(/<\s*(\/?)\s*([\w:-]+)[^>]*>/g)) {
    const name=match[2].toLowerCase();
    if (match[1]) depth=Math.max(0,depth-1);
    else {
      if (!/^(br|img|hr|meta|input|link)$/.test(name) && !match[0].endsWith('/>') && ++depth>128)
        throw RangeError();
    }
  }
  return body;
}

function previewJob(job,signal) {
  if (signal.aborted) throw Error();
  if (!window.Worker) return preparePreview(job);
  const code = [job.type==='markdown' ? markedSource : '', '\n', decodeText.toString(), '\n',
    pageOffsets.toString(), '\n',parseTable.toString(), '\n',structuredPreview.toString(), '\n',preparePreview.toString(), '\nonmessage = ({data}) => postMessage(preparePreview(data));'];
  const url = URL.createObjectURL(new Blob(code,{type:'text/javascript'}));
  return new Promise((resolve,reject) => {
    let worker;
    try { worker = new Worker(url); }
    finally { URL.revokeObjectURL(url); }
    const stop = () => finish(reject,new Error());
    function finish(callback,value) {
      worker.terminate();
      signal.removeEventListener('abort',stop);
      callback(value);
    }
    signal.addEventListener('abort',stop,{once:true});
    worker.onmessage = event => finish(resolve,event.data);
    worker.onerror = event => { event.preventDefault(); stop(); };
    worker.postMessage(job,job.data ? [job.data.buffer] : []);
  });
}

// Never insert a shared document into the receiver DOM. The frame has a unique
// origin, no scripts, forms or network access, and inert content cannot navigate.
function renderMarkup(text,type) {
  if (type==='svg') {
    const image = node('img');
    image.alt = 'SVG 预览';
    image.onerror = () => {
      if (image.src===imageURL) {
        $('previewRendered').removeAttribute('aria-busy');
        image.replaceWith(node('p','文件损坏或格式不受支持'));
      }
    };
    image.src = imageURL = URL.createObjectURL(new Blob([text],{type:'image/svg+xml;charset=utf-8'}));
    return image;
  }
  const frame = node('iframe');
  frame.setAttribute('sandbox','');
  frame.referrerPolicy = 'no-referrer';
  frame.title = '渲染预览';
  const markdown = type!=='html';
  const theme = document.documentElement?.style;
  const color = markdown && theme?.getPropertyValue('--text') || '#202124';
  const background = markdown && theme?.getPropertyValue('--field') || '#fff';
  const accent = markdown && theme?.getPropertyValue('--accent') || '#1559ad';
  frame.srcdoc = '<!doctype html><html inert><head><meta charset="utf-8">'+
    '<meta http-equiv="Content-Security-Policy" content="default-src \'none\'; style-src \'unsafe-inline\'; img-src data:; base-uri \'none\'; form-action \'none\'">'+
    '<meta http-equiv="x-dns-prefetch-control" content="off">'+
    '<style>body{font:15px/1.65 system-ui;margin:18px;overflow-wrap:anywhere;color:'+color+';background:'+background+'}'+
    'a{color:'+accent+'}pre,code{font-family:monospace}pre{overflow:auto;padding:12px;background:#8882;border-radius:8px}'+
    'img{max-width:100%}table{border-collapse:collapse}th,td{border:1px solid #8887;padding:5px 10px}'+
    'blockquote{margin-left:0;padding-left:1em;border-left:3px solid '+accent+'}</style></head>'+
    text;
  return frame;
}

$('previewModes').onkeydown = event => {
  if (!['ArrowLeft','ArrowRight','Home','End'].includes(event.key)) return;
  event.preventDefault();
  const toSource = event.key==='Home' || (event.key!=='End' && $('previewFrame').hidden);
  const next = $(toSource ? 'previewSourceTab' : 'previewRenderedTab');
  next.click();
  next.focus();
};

function previewPager(pages,display,stream) {
  let page = 0, rendered = false;
  function update(mode = rendered) {
    rendered = mode;
    const index = stream?.index || 0, offset = stream?.offset || 0;
    $('previewPager').hidden = stream ? rendered && stream.whole : rendered || pages<=1;
    $('previewPage').textContent = (rendered ? index+1 : offset+page+1)+' / '+
      (stream?.more ? '…' : rendered ? index+1 : offset+pages);
    const more = stream?.more || (!rendered && page+1<pages);
    const hint = $('previewHint');
    const label = stream?.moving ? '正在加载…' : stream?.prefetching ? '正在预读后续内容…' :
      more ? '还有内容，请翻页继续' : '已到末页';
    if (label!==hint.textContent) hint.textContent = label;
    hint.setAttribute('aria-busy',String(!!(stream?.moving || stream?.prefetching)));
    $('previewPrevious').disabled = !!stream?.moving || (index===0 && (rendered || page===0));
    $('previewNext').disabled = !!stream?.moving || !more;
  }
  function show(index) {
    page = index;
    display(page);
    update();
  }
  function turn(direction) {
    if (stream?.moving) return;
    const next = page+direction;
    if (rendered || next<0 || next>=pages) return stream?.turn(direction);
    show(next);
  }
  $('previewPrevious').onclick = () => turn(-1);
  $('previewNext').onclick = () => turn(1);
  if (stream) stream.update = update;
  show(stream?.backwards ? pages-1 : 0);
  return update;
}

// Keep byte offsets for backtracking but retain only adjacent decoded ranges.
// The first range is small so the user can start reading on a slow link.
async function previewStream(file,request,loaded) {
  const signal = request.signal, local = localBlob(file), meter = {bytes:0};
  const direct = !local && file.onDemand && browserDownload({...file,preview:true},signal,meter);
  const ranges = [{first:0,offset:0}], cache = new Map();
  let encoding, current;
  async function load(index) {
    const {first,offset} = ranges[index];
    const end = Math.min(file.size,first+(index || local ? 131072 : 16384));
    const part = local ? local.slice(first,end) : direct ? await direct.read(first,end-1) : null;
    if (signal.aborted) throw Error();
    const blob = part || await readChunk(file,first,end-1,signal,meter,'preview');
    const data = new Uint8Array(await blob.arrayBuffer());
    if (signal.aborted || data.length!==end-first) throw Error();
    const job = {type:'text',data,encoding,partial:end<file.size,continuation:first>0};
    const result = await previewJob(job,signal);
    if (signal.aborted || !result.text) throw Error();
    encoding = result.encoding;
    const next = first+result.consumed;
    const more = next<file.size;
    if (more) ranges[index+1] = {first:next,offset:offset+result.offsets.length-1};
    return {...result,index,offset,more};
  }
  function read(index) {
    if (!cache.has(index)) {
      const pending = load(index);
      cache.set(index,pending);
      // Failed speculative reads are retried when the user actually turns the page.
      pending.catch(() => { if (cache.get(index)===pending) cache.delete(index); });
    }
    return cache.get(index);
  }
  async function show(index,backwards) {
    const section = await read(index);
    if (signal.aborted) return;
    loaded();
    previewRender?.abort();
    previewRender = null;
    $('previewRendered').textContent = '';
    $('previewRendered').removeAttribute('aria-busy');
    $('previewError').textContent = '';
    previewBody.textContent = '';
    // The user may have switched tabs while this request was in flight.
    const rendered = $('previewFrame').hidden;
    const state = current = {...section,backwards,rendered,signal,async turn(direction) {
      if (state!==current || state.moving || signal.aborted) return;
      state.moving = true;
      state.update();
      $('previewError').textContent = '';
      try { await show(index+direction,direction<0); }
      catch {
        if (!signal.aborted && state===current) {
          state.moving = false;
          state.update();
          $('previewError').textContent = '读取失败，可再次翻页重试';
        }
      }
    }};
    state.prefetching = section.more && !cache.has(index+1);
    previewText(section.text,file,section.offsets,state);
    for (const key of cache.keys()) if (Math.abs(index-key)>1) cache.delete(key);
    if (state.prefetching) {
      function settled() {
        if (signal.aborted || current!==state) return;
        state.prefetching = false;
        state.update();
      }
      read(index+1).then(settled,settled);
    }
  }
  await show(0,false);
}

function paintCode(pre,text,type) {
  if (!type) { pre.textContent = text; return; }
  pre.textContent = '';
  let offset = 0, start = 0, state = 0, count = 0;
  // File content enters only text nodes. Bound DOM work for dense source.
  for (const line of text.split('\n')) {
    const tokens = codeSpans(line,type,state);
    state = tokens[0];
    for (let i=1; i<tokens.length; i+=3) {
      const at = offset+tokens[i], end = at+tokens[i+1];
      if (at>start) pre.append(text.slice(start,at));
      pre.append(node('span',text.slice(at,end),'syntax'+tokens[i+2]));
      start = end;
      if (++count===8192) { pre.append(text.slice(start)); return; }
    }
    offset += line.length+1;
  }
  if (start<text.length) pre.append(text.slice(start));
}

function tableEditor(grid,edit) {
  const view = node('div','','grid'), table = node('table');
  view.append(table);
  // Focus selects the cell. Only an explicit edit opens a text control. Never interpret
  // HTML from a pasted cell or evaluate spreadsheet formulas.
  grid.rows.forEach((row,r) => {
    const tr = node('tr');
    table.append(tr);
    for (let c=0; c<grid.width; c++) {
      const cell = node(r ? 'td' : 'th',row[c]?.value);
      cell.tabIndex = 0;
      cell.onclick = () => {
        if (!cell.children.length) cell.focus({preventScroll:true});
      };
      cell.onkeydown = event => {
        if (event.key==='F2' && !cell.children.length) {
          event.preventDefault();
          beginEdit();
        }
      };
      cell.ondblclick = beginEdit;
      function beginEdit() {
        if (saving || cell.children.length) return;
        const input = node('textarea');
        input.setAttribute('aria-label','第 '+(r+1)+' 行，第 '+(c+1)+' 列');
        input.value = row[c]?.value || '';
        input.rows = Math.min(8,input.value.split('\n').length);
        input.oninput = () => {
          editCell(grid,r,c,input.value);
          input.rows = Math.min(8,input.value.split('\n').length);
          edit.changed();
        };
        function finish() {
          input.onblur = null;
          cell.textContent = row[c]?.value || '';
        }
        input.onblur = finish;
        input.onkeydown = event => {
          if (event.key!=='Enter' || event.isComposing || event.keyCode===229) return;
          event.preventDefault();
          if (event.altKey) {
            input.setRangeText('\n',input.selectionStart,input.selectionEnd,'end');
            input.oninput();
          } else {
            finish();
            cell.focus({preventScroll:true});
          }
        };
        cell.textContent = '';
        cell.append(input);
        input.focus();
      }
      tr.append(cell);
    }
  });
  return view;
}

function previewText(text,file,offsets,stream) {
  previewBody.className = 'text';
  const copy = $('previewCopy');
  copy.hidden = false;
  copy.textContent = copy.title = '复制全文';
  copy.onclick = () => copyContent(copy,stream ? readForCopy(file,stream.signal) : text);
  const pages = offsets.length-1;
  const language = !file.note && codeType(file.name);
  if (language) previewBody.className += ' code';
  const content = node('pre');
  previewBody.append(content);
  const updatePager = previewPager(pages,page => {
    paintCode(content,text.slice(offsets[page],offsets[page+1]),language);
    previewBody.scrollLeft = previewBody.scrollTop = 0;
  },stream);
  previewViews(file,() => text,updatePager,stream);
}

function previewViews(file,read,updatePager,stream,edit) {
  const type = !file.note && markupType(file.name);
  if (!type) return;
  const whole = type!=='markdown' && type!=='html';
  const table = type==='csv' || type==='tsv';
  if (stream) stream.whole = whole;
  const source = $('previewSourceTab'), rendered = $('previewRenderedTab'), panel = $('previewRendered');
  rendered.textContent = table ? '表格预览' : '渲染预览';
  const modes = $('previewModes'), frame = $('previewFrame');
  modes.hidden = false;
  function switchMode(showRendered) {
    if (frame.hidden!==showRendered) modes.setAttribute('data-view',showRendered ? 'rendered' : 'source');
    source.setAttribute('aria-selected',String(!showRendered));
    rendered.setAttribute('aria-selected',String(showRendered));
    source.tabIndex = showRendered ? -1 : 0;
    rendered.tabIndex = showRendered ? 0 : -1;
    frame.hidden = showRendered;
    updatePager(showRendered);
    panel.hidden = !showRendered;
    if (!showRendered) {
      if (edit) edit.leave();
      if (previewRender || edit) {
        previewRender?.abort();
        previewRender = null;
        panel.textContent = '';
        panel.removeAttribute('aria-busy');
      }
      return;
    }
    if (panel.children.length || previewRender) return;
    const task = previewRender = new AbortController();
    panel.setAttribute('aria-busy','true');
    $('previewError').textContent = '';
    function display(body) {
      if (previewRender!==task) return;
      panel.textContent = '';
      if (table && edit) {
        panel.append(tableEditor(body,edit));
        edit.enter(body);
        panel.removeAttribute('aria-busy');
        previewRender = null;
        return;
      }
      const content = renderMarkup(body,type);
      const done = () => {
        if (panel.children[0]===content) panel.removeAttribute('aria-busy');
      };
      content.addEventListener('load',done,{once:true});
      content.addEventListener('error',done,{once:true});
      panel.append(content);
      previewRender = null;
    }
    function failed() {
      if (previewRender!==task) return;
      switchMode(false);
      $('previewError').textContent = '无法渲染此文档，已切回纯文本';
      source.focus();
    }
    try {
      if (whole && type!=='svg' && file.size>2*1024*1024) throw RangeError();
      const result = edit && table ? previewJob({type:'grid',text:read(),format:type},task.signal) :
        stream && whole ? readFile(file,task).then(data => {
        if (task.signal.aborted) throw Error();
        return previewJob({type,data},task.signal);
      }) : previewJob({type,text:read()},task.signal);
      if (typeof result?.then!=='function') display(result);
      else {
        panel.append(node('p','正在渲染…'));
        result.then(display).catch(failed);
      }
    } catch { failed(); }
  }
  source.onclick = () => switchMode(false);
  rendered.onclick = () => switchMode(true);
  switchMode(!!stream?.rendered || !!(edit && table && file.size));
}

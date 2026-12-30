import assert from 'node:assert/strict';
import { test } from 'node:test';
import { file, receiver, servePreview, settle } from './fixture.mjs';

test('long preview preserves characters across pages and UTF-16 BOMs',async () => {
  const page = receiver(1);
  await settle();
  const {previewBody,previewNext,previewPrevious,previewPage} = page.elements;
  const prefix = 'a'.repeat(16383)+'🌿', suffix = '尾页';
  const data = Buffer.from('\ufeff'+prefix+suffix,'utf16le');
  page.fetch = async () => new Response(data,{headers:{'Content-Length':data.length}});
  await page.showPreview({...file,size:data.length});
  assert.equal(previewPage.textContent,'1 / 2');
  assert.equal(page.elements.previewHint.textContent,'还有内容，请翻页继续');
  assert.equal(previewBody.children[0].textContent,prefix);
  previewBody.scrollLeft = 4000;
  previewBody.scrollTop = 300;
  previewNext.onclick();
  assert.deepEqual([previewBody.scrollLeft,previewBody.scrollTop],[0,0]);
  assert.equal(previewBody.children[0].textContent,suffix);
  assert.equal(page.elements.previewHint.textContent,'已到末页');
  assert.equal(previewNext.disabled,true);
  previewPrevious.onclick();
  assert.equal(previewBody.children[0].textContent,prefix);
});

test('preview rejects binary and incomplete files, and discards late responses',async () => {
  const page = receiver(1);
  await settle();
  const {previewBody,previewClose} = page.elements;
  page.fetch = async () => new Response('abcd',{headers:{'Content-Length':5}});
  await page.showPreview(file);
  assert.match(previewBody.textContent,/无法读取/);
  page.fetch = async () => new Response('a\0bc',{headers:{'Content-Length':4}});
  await page.showPreview(file);
  assert.match(previewBody.textContent,/损坏或格式/);
  let release, signal;
  page.fetch = (path,options) => {
    signal = options.signal;
    return new Promise(resolve => { release = resolve; });
  };
  const pending = page.showPreview(file);
  previewClose.onclick();
  assert.ok(signal.aborted);
  release(new Response('abcd',{headers:{'Content-Length':4}}));
  await pending;
  assert.equal(previewBody.textContent,'');
  assert.equal(previewBody.children.length,0);
});

test('preview renders large tables and lets the browser decode large images asynchronously',async () => {
  const page = receiver(1);
  await settle();
  const {previewRenderedTab,previewFrame,previewRendered,previewBody,previewError} = page.elements;
  async function open(name,data) {
    page.fetch = async () => new Response(data,{headers:{'Content-Length':data.length}});
    await page.showPreview({...file,name,size:data.length});
  }
  await open('complex.html',Buffer.from('<table><tr>'+'<td>x</td>'.repeat(8193)+'</tr></table>'));
  previewRenderedTab.onclick();
  assert.ok(previewFrame.hidden && !previewRendered.hidden);
  assert.equal(previewError.textContent,'');
  assert.ok(previewRendered.children[0].srcdoc.includes('<td>x</td>'));
  const png = Buffer.alloc(24);
  png.write('\x89PNG\r\n\x1a\n',0,'latin1');
  png.writeUInt32BE(10000,16);
  png.writeUInt32BE(5000,20);
  await open('huge.png',png);
  assert.equal(previewBody.children[0].decoding,'async');
  page.fetch = async () => assert.fail('large images stream directly into the native decoder');
  await page.showPreview({...file,imageFile:true,size:50*1024*1024});
  assert.equal(previewBody.children[0].src,'/s/key/get/abc');
  assert.equal(page.elements.previewMediaStatus.textContent,'正在加载完整图片…');
  previewBody.children[0].onerror();
  assert.ok(page.elements.previewMediaStatus.hidden);
  assert.match(previewBody.textContent,/损坏/);
});

test('long-running workers stay cancellable without a wall-clock cutoff',async () => {
  const page = receiver(1);
  await settle();
  let job;
  page.Worker = class {
    constructor() { job = this; }
    postMessage() {}
    terminate() { this.stopped = true; }
  };
  const {previewRenderedTab:render,previewSourceTab:source,previewRendered,previewError,previewClose} = page.elements;
  page.fetch = async () => new Response('# Hi',{headers:{'Content-Length':4}});
  await page.showPreview({...file,name:'test.md'});
  render.onclick();
  const old = job;
  assert.equal(previewRendered.attributes['aria-busy'],'true');
  source.onclick();
  assert.equal(previewRendered.attributes['aria-busy'],undefined);
  assert.equal(old.stopped,true);
  old.onmessage({data:'<h1>Late</h1>'});
  await settle();
  assert.equal(previewRendered.children.length,0);
  render.onclick();
  const deadline = [...page.timers].find(([,ms])=>ms===5000);
  assert.ok(!deadline && !job.stopped && !previewRendered.hidden);
  previewClose.onclick();
  assert.ok(job.stopped);
  assert.equal(previewError.textContent,'');
});

test('large preview displays the first range, tolerates a stall and retries only the failed page',async () => {
  const page = receiver(1);
  await settle();
  const {previewBody,previewNext,previewPrevious,previewError,previewClose} = page.elements;
  const size = 64*1024*1024, ranges = [];
  let rejectRange, signal;
  page.fetch = async (_,options) => {
    signal = options.signal;
    const range = options.headers.Range;
    ranges.push(range);
    const [first,last] = range.slice(6).split('-').map(Number);
    if (ranges.length===2 || ranges.length>3)
      return new Promise((_,reject) => { rejectRange = reject; });
    const data = Buffer.alloc(last-first+1,'x');
    if (first===0) data[data.length-1] = 0xf0;
    else data.write('🌿');
    return new Response(data,{status:206,headers:{'Content-Length':data.length,
      'Content-Range':'bytes '+first+'-'+last+'/'+size,'X-File-SHA256':file.sha256}});
  };
  await page.showPreview({...file,size});
  assert.deepEqual(ranges,['bytes=0-16383','bytes=16383-147454']);
  const hint = page.elements.previewHint;
  assert.equal(hint.attributes['aria-busy'],'true');
  assert.match(hint.textContent,/预读/);
  assert.equal(previewBody.children[0].textContent,'x'.repeat(16383));
  const pending = previewNext.onclick();
  assert.match(hint.textContent,/正在加载/);
  assert.ok(previewNext.disabled);
  assert.equal(previewBody.children[0].textContent,'x'.repeat(16383));
  rejectRange(Error('offline'));
  await pending;
  assert.match(previewError.textContent,/重试/);
  assert.equal(hint.attributes['aria-busy'],'false');
  assert.ok(!previewNext.disabled);
  await previewNext.onclick();
  assert.equal(ranges[1],ranges[2]);
  assert.ok(previewBody.children[0].textContent.startsWith('🌿'));
  await previewPrevious.onclick();
  assert.equal(previewBody.children[0].textContent,'x'.repeat(16383));
  assert.equal(hint.textContent,'还有内容，请翻页继续');
  previewClose.onclick();
  assert.ok(signal.aborted);
  rejectRange(Error('closed'));
  await settle();
  assert.equal(previewBody.children.length,0);
});

test('structured previews join a split quoted record and avoid full reads for oversized input',async () => {
  const page = receiver(1);
  await settle();
  const {previewPager,previewRenderedTab,previewSourceTab,previewRendered,previewBody,previewError} = page.elements;
  let whole = 0;
  const open = async (name,text) => {
    const data = Buffer.from(text);
    page.fetch = (_,options) => {
      if (!options.headers) ++whole;
      return servePreview(data,options);
    };
    await page.showPreview({...file,name,textFile:true,size:data.length});
    previewRenderedTab.onclick?.();
    await settle();
  };
  await open('split.csv','title,body\r\n1,"'+'a'.repeat(17000)+'\nlast line"');
  assert.ok(previewPager.hidden);
  assert.match(previewRendered.children[0].srcdoc,/a<br>last line/);
  previewSourceTab.onclick();
  assert.ok(!previewPager.hidden && previewBody.children[0].textContent.startsWith('title,body'));
  await open('large.json',' '.repeat(2*1024*1024)+'[]');
  assert.equal(whole,1);
  assert.ok(!previewPager.hidden && !previewRenderedTab.onclick && !previewError.textContent);
});

test('finishing source prefetch never puts a partial-content hint on a complete SVG',async () => {
  const page = receiver(1);
  await settle();
  const {previewPager,previewHint,previewRenderedTab,previewSourceTab,previewRendered} = page.elements;
  const data = Buffer.from('<svg xmlns="http://www.w3.org/2000/svg">'+' '.repeat(20000)+'</svg>');
  let finish;
  page.fetch = (_,options) => {
    if (!options.headers || options.headers.Range.startsWith('bytes=0-')) return servePreview(data,options);
    return new Promise(resolve => {finish = () => resolve(servePreview(data,options));});
  };
  await page.showPreview({...file,textFile:true,name:'drawing.svg',size:data.length});
  assert.equal(previewHint.attributes['aria-busy'],'true');
  previewRenderedTab.onclick();
  await settle();
  previewRendered.children[0].listeners.load();
  finish();
  await settle();
  assert.ok(previewPager.hidden);
  previewSourceTab.onclick();
  assert.ok(!previewPager.hidden);
  assert.equal(previewHint.attributes['aria-busy'],'false');
  assert.equal(previewHint.textContent,'还有内容，请翻页继续');
  page.elements.previewClose.onclick();
});

test('a late UTF-16 section keeps the selected tab and the full-copy request cancels on close',async () => {
  const page = receiver(1,{clipboard:{writeText:async () => assert.fail('closed preview copied text')}});
  await settle();
  const {previewBody,previewNext,previewFrame,previewSourceTab,previewRenderedTab,previewCopy,previewClose} = page.elements;
  const prefix = 'a'.repeat(8190), tail = '🌿 end';
  const data = Buffer.from('\ufeff'+prefix+tail,'utf16le');
  let finish,copySignal;
  page.fetch = (_,options) => {
    if (!options.headers) {
      copySignal = options.signal;
      return new Promise(() => {});
    }
    if (options.headers.Range.startsWith('bytes=0-')) return servePreview(data,options);
    return new Promise(resolve => { finish = () => resolve(servePreview(data,options)); });
  };
  await page.showPreview({...file,textFile:true,name:'note.md',size:data.length});
  assert.equal(previewBody.children[0].textContent,prefix);
  const next = previewNext.onclick();
  previewRenderedTab.onclick();
  finish();
  await next;
  assert.ok(previewFrame.hidden);
  previewSourceTab.onclick();
  assert.equal(previewBody.children[0].textContent,tail);
  const pending = previewCopy.onclick();
  previewClose.onclick();
  await pending;
  assert.ok(copySignal.aborted);
});

test('slow but active preview renews its idle deadline on each received block',async () => {
  const page = receiver(1);
  await settle();
  let stream;
  page.fetch = async () => new Response(new ReadableStream({start(c){stream=c;}}),{headers:{'Content-Length':4}});
  const pending = page.showPreview(file);
  const deadline = () => [...page.timers].find(([,ms])=>ms===30000)?.[0];
  const before = deadline();
  stream.enqueue(Buffer.from('ab'));
  await settle();
  assert.ok(before && deadline() && deadline()!==before && !page.timers.has(before));
  stream.enqueue(Buffer.from('cd'));
  stream.close();
  await pending;
  assert.equal(page.elements.previewBody.children[0].textContent,'abcd');
});

test('a stalled read times out and late bytes cannot reopen a closed preview',async () => {
  const page = receiver(1);
  await settle();
  let respond,signal;
  page.fetch = (_,options) => {
    signal = options.signal;
    return new Promise(resolve => { respond = resolve; });
  };
  const pending = page.showPreview(file);
  const slow = [...page.timers].find(([,ms])=>ms===1500);
  slow[0]();
  assert.match(page.elements.previewBody.textContent,/读取较慢/);
  assert.equal(page.elements.previewBody.attributes['aria-busy'],'true');
  const deadline = [...page.timers].find(([,ms])=>ms===30000);
  assert.ok(deadline);
  deadline[0]();
  await pending;
  assert.ok(signal.aborted);
  assert.match(page.elements.previewBody.textContent,/读取超时/);
  assert.equal(page.elements.previewBody.attributes['aria-busy'],'false');
  page.elements.previewClose.onclick();
  respond(new Response('late',{headers:{'Content-Length':4}}));
  await settle();
  assert.equal(page.elements.previewBody.textContent,'');
});

test('a paged note retains edits and complete unmodified pages when copied',async () => {
  let copied;
  const page = receiver(1,{clipboard:{writeText:async value=>{copied=value;}}});
  await settle();
  const text = 'a'.repeat(150000);
  const {previewBody,previewNext,previewPrevious,previewCopy} = page.elements;
  page.fetch = async () => new Response(text,{headers:{'Content-Length':text.length}});
  await page.showPreview({...file,note:'a',mine:true,size:text.length});
  const editor = previewBody.children[0];
  assert.equal(editor.value.length,16384);
  editor.value='new';
  editor.oninput();
  previewNext.onclick();
  assert.equal(editor.value.length,16384);
  previewPrevious.onclick();
  assert.equal(editor.value,'new');
  await previewCopy.onclick();
  assert.equal(copied,'new'+text.slice(16384));
});

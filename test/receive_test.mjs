import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import { runInNewContext } from 'node:vm';
import { webcrypto } from 'node:crypto';
import { File } from 'node:buffer';
import { test } from 'node:test';

const html = readFileSync(new URL('../src/receive.html', import.meta.url), 'utf8')
  .replace('/*structured-preview*/',() => readFileSync(new URL('../src/structured-preview.js',import.meta.url),'utf8'))
  .replace('/*browser-share*/',() => readFileSync(new URL('../src/browser-share.js',import.meta.url),'utf8'))
  .replace('/*marked*/',() => readFileSync(new URL('../vendor/marked.umd.js',import.meta.url),'utf8'))
  .replace('/*sha256*/',() => readFileSync(new URL('../vendor/sha256.umd.min.js',import.meta.url),'utf8'));
const file = {host:'pc',source:'Desktop',id:'abc', name:'演示 + #.txt', size:4, sha256:'hash'};
const settle = () => new Promise(resolve => setImmediate(resolve));

// Run the actual page scripts with a silent WebSocket and a controllable clock.
function receiver(readyState, navigator = {}, screen = {}, protocol = 'http:') {
  const timers = new Map(), events = {};
  const element = tag => ({
    tag, attributes:{}, style:{}, listeners:{},
    focus() {}, remove() { this.removed = true; },
    addEventListener(type,fn,options) {
      this.listeners[type] = fn;
      options?.signal?.addEventListener('abort',() => delete this.listeners[type]);
    },
    setAttribute(key,value) { this.attributes[key] = value; },
    removeAttribute(key) { delete this.attributes[key]; },
    children: [],
    append(...nodes) { this.children.push(...nodes); },
    prepend(...nodes) { this.children.unshift(...nodes); },
    set textContent(text) { this.children = []; this.text = text; },
    get textContent() {
      return (this.text || '')+this.children.map(child => typeof child==='string' ? child : child.textContent).join('');
    }
  });
  const elements = Object.fromEntries(Array.from(html.matchAll(/ id="([^"]+)"([^>]*)>/g),
    ([, id, attrs]) => [id, Object.assign(element(), {hidden:attrs.includes('hidden')})]));
  elements.readerDialog.showModal = function() { this.open = true; };
  elements.readerDialog.close = function() { this.open = false; };
  elements.preview.showModal = function() { this.open = true; };
  elements.preview.close = function() { this.open = false; this.onclose(); };
  elements.qrDialog.showModal = function() { this.open = true; };
  elements.qrDialog.close = function() { this.open = false; };
  for (const dialog of [elements.editConflict,elements.editWarning]) {
    dialog.showModal = function() { assert.ok(!this.open); this.open = true; };
    dialog.close = function() { this.open = false; };
  }
  elements.nameConflict.showModal = function() { assert.ok(!this.open); this.open = true; };
  elements.nameConflict.close = function(value) { this.open = false; this.returnValue = value; this.onclose(); };
  const pickers = Array.from(html.matchAll(/<button data-picker="([^"]+)"([^>]*)>/g),
    ([, picker, attrs]) => Object.assign(element('button'), {dataset:{picker},hidden:attrs.includes('hidden')}));
  const document = {
    hidden:false, createElement:element, getElementById:id => elements[id],
    createElementNS:(namespaceURI,tag) => Object.assign(element(tag),{namespaceURI}),
    querySelectorAll:selector => selector==='[data-picker]' ? pickers : [], addEventListener:(name, fn) => events[name] = fn
  };
  const page = {
    document, navigator, screen, pickers, location:{pathname:'/s/key', host:'localhost',protocol},
    addEventListener:(name, fn) => events[name] = fn,
    WebSocket:function(url) {
      return page.socket = {
        readyState,url,
        send(message) { this.sent = message; },
        close() { this.readyState = 3; }
      };
    },
    setTimeout(fn, ms) { timers.set(fn, ms); return fn; },
    clearTimeout(id) { timers.delete(id); },
    performance:{now:() => page.now}, now:0,
    setInterval(fn,ms) { page.interval = fn; return fn; },
    clearInterval(id) { if (page.interval===id) page.interval = null; },
    AbortController, crypto:webcrypto, TextDecoder, TextEncoder, Blob, File, URL,
    files:[],
    async fetch(path) {
      assert.equal(path, '/s/key/files');
      return {ok:true, json:async () => ({files:page.files, uploads:true})};
    },
    async tick(ms) {
      const next = [...timers].sort((a,b) => a[1]-b[1])[0];
      assert.ok(next, 'visible receiver stopped checking for files');
      if (ms) assert.equal(next[1], ms);
      timers.delete(next[0]);
      next[0]();
      await settle();
    },
    elements, events, timers
  };
  page.window = page;
  for (const [,script] of html.matchAll(/<script>([\s\S]*?)<\/script>/g))
    runInNewContext(script, page);
  return page;
}

for (const secure of [false,true]) {
  test('control and desktop sockets follow '+(secure ? 'HTTPS' : 'HTTP'), () => {
    const page = receiver(1,{}, {},secure ? 'https:' : 'http:');
    const prefix = secure ? 'wss://' : 'ws://';
    assert.equal(page.socket.url,prefix+'localhost/s/key/live');
    const nonce = 'd'.repeat(32);
    const cmd = {ip:'192.168.1.4',port:6000,start:0,nonce,secure};
    const data = new Blob(['abc']);
    let rejected = false;
    page.serveDesktop({...cmd,secure:!secure},data,() => { rejected = true; });
    assert.equal(rejected,true);
    assert.equal(page.socket.url,prefix+'localhost/s/key/live');
    page.serveDesktop(cmd,data,() => {});
    assert.equal(page.socket.url,prefix+'192.168.1.4:6000/'+nonce);
    page.stopServing();
  });
}

test('the desktop QR enlarges even on a read-only page and closes when its link is unavailable',async () => {
  const page = receiver(1);
  const {shareQr,showQr,qrDialog,largeQr,qrClose} = page.elements;
  shareQr.src = 'data:image/png;base64,desktop';
  assert.equal(showQr.hidden,true);
  page.fetch = async () => ({ok:true,json:async () => ({files:[],uploads:false})});
  await page.refresh();
  assert.equal(showQr.hidden,false);
  showQr.onclick();
  assert.equal(qrDialog.open,true);
  assert.equal(largeQr.src,shareQr.src);
  qrClose.onclick();
  assert.equal(qrDialog.open,false);
  showQr.onclick();
  page.events.offline();
  assert.equal(qrDialog.open,false);
  assert.equal(showQr.hidden,true);
  await page.refresh();
  assert.equal(showQr.hidden,false);
  showQr.onclick();
  page.fetch = async () => ({ok:false,status:410});
  await page.refresh();
  assert.equal(qrDialog.open,false);
  assert.equal(showQr.hidden,true);
});

test('a tab identifies itself privately and disconnects only when it leaves', async () => {
  const page = receiver(1);
  let owner;
  page.fetch = async (path,options) => {
    owner = options.headers['X-Riwo-Client'];
    return {ok:true,json:async () => ({files:[],uploads:true})};
  };
  page.socket.onopen();
  await settle();
  assert.match(owner,/^[0-9a-f]{32}$/);
  assert.equal(page.socket.sent,owner);
  page.document.hidden = true;
  page.events.visibilitychange();
  assert.equal(page.socket.readyState,1);
  page.events.pagehide();
  assert.equal(page.socket.readyState,3);
  assert.equal(page.socket.onclose,null);
  assert.equal(page.timers.size,0);
  page.document.hidden = false;
  page.events.pageshow();
  await settle();
  assert.equal(typeof page.socket.onopen,'function');
  assert.equal(page.timers.size,1);
});

for (const [state, reason] of [[0, 'handshake stalls'], [1, 'notification is lost']]) {
  test('empty list recovers when ' + reason, async () => {
    const page = receiver(state);
    await settle();
    assert.match(page.elements.files.children[0].textContent, /等待/);
    page.files = [file];
    await page.tick(3000);
    const row = page.elements.files.children[0];
    assert.equal(row.children[2].href,'/s/key/get/abc');
  });
}

for (const [device, navigator, mobile, screen] of [
  ['PC', {userAgentData:{mobile:false},userAgent:'Windows NT 10.0'}, false],
  ['touch PC', {platform:'Win32',maxTouchPoints:10}, false],
  ['touch laptop', {platform:'Win32',maxTouchPoints:10}, false, {width:1366,height:768}],
  ['small PC window', {platform:'Linux x86_64',maxTouchPoints:0}, false, {width:360,height:760}],
  ['mobile embedded browser', {userAgent:'Mozilla/5.0 AppleWebKit/537.36 Mobile Safari/537.36'}, true],
  ['phone requesting desktop site', {userAgent:'Mozilla/5.0 (X11; Linux x86_64)',maxTouchPoints:5}, true, {width:390,height:844}],
  ['landscape phone', {userAgentData:{mobile:false},maxTouchPoints:1}, true, {width:844,height:390}],
  ['HarmonyOS 5 phone in ArkWeb', {userAgent:'Mozilla/5.0 (Phone; OpenHarmony 5.0) ArkWeb/4.1.6.1 Mobile'}, true],
  ['HarmonyOS 6 phone in Huawei Browser', {userAgent:'Mozilla/5.0 (Phone; OpenHarmony 6.0) ArkWeb/6.0 Mobile HuaweiBrowser/5.1'}, true],
  ['HarmonyOS phone without mobile token', {userAgent:'Mozilla/5.0 (Phone; OpenHarmony 6.0) ArkWeb/6.0'}, true],
  ['HarmonyOS tablet', {userAgent:'Mozilla/5.0 (Tablet; OpenHarmony 6.0) ArkWeb/6.0'}, true],
  ['HarmonyOS computer', {userAgent:'Mozilla/5.0 (PC; OpenHarmony 6.0) ArkWeb/6.0'}, false],
  ['HarmonyOS 2in1', {userAgent:'Mozilla/5.0 (2in1; OpenHarmony 6.0) ArkWeb/6.0'}, false],
  ['Android platform hint', {userAgentData:{mobile:false,platform:'Android'}}, true],
  ['mobile client hint', {userAgentData:{mobile:true}}, true],
  ['Android', {userAgent:'Mozilla/5.0 (Linux; Android 14)'}, true],
  ['iPhone', {userAgent:'Mozilla/5.0 (iPhone; CPU iPhone OS 17)'}, true],
  ['iPad in desktop mode', {platform:'MacIntel',maxTouchPoints:5}, true],
  ['Mac', {platform:'MacIntel',maxTouchPoints:0}, false]
]) {
  test(device+' shows the appropriate upload choices',async () => {
    const page = receiver(1,navigator,screen);
    await settle();
    assert.equal(page.elements.choices.hidden,false);
    const available = page.pickers.filter(p => !p.hidden);
    assert.deepEqual(available.map(p => p.dataset.picker),mobile ? ['album','camera','input'] : ['input']);
    assert.equal(typeof page.elements.note.onclick,'function');
    for (const picker of available) {
      const input = page.elements[picker.dataset.picker];
      let opened = false;
      input.click = () => { opened = true; };
      picker.onclick();
      assert.equal(opened,true);
      assert.equal(typeof input.onchange,'function');
    }
  });
}

test('a touch phone in desktop mode can report a wide screen and generic platform',async () => {
  const page = receiver(1,{platform:'Linux x86_64',maxTouchPoints:1},{width:980,height:2100});
  await settle();
  page.orientation = 0;
  assert.equal(page.isMobileDevice(),true);
  page.navigator.maxTouchPoints = 0;
  assert.equal(page.isMobileDevice(),false);
});

test('only two tabs and one direct download link per external share',async () => {
  const page = receiver(1);
  const url = 'http://192.168.0.5:9876/lan/abc/get/xyz';
  page.files = [file,{...file,id:'mine',mine:true},{...file,id:'xyz',source:'Tablet',url}];
  await settle();
  const {files,tabs} = page.elements;
  assert.deepEqual(tabs.children.map(tab => tab.textContent),['本机分享1','外部分享2']);
  assert.deepEqual(tabs.children.map(tab => tab.children[0].textContent),['1','2']);
  assert.equal(files.children.length,2);
  assert.match(files.children[1].children[0].children[1].textContent,/Tablet/);
  for (const [i,href] of ['/s/key/get/abc',url].entries()) {
    const row = files.children[i];
    assert.equal(row.children.length,4);
    assert.equal(row.children[1].children.at(-1).textContent,'复制');
    assert.match(row.children[1].attributes['aria-label'],/^复制 /);
    assert.equal(row.children[3].children[1].textContent,'在线查看');
    assert.equal(row.oncontextmenu,undefined);
    const link = row.children[2];
    assert.equal(link.tag,'a');
    assert.equal(link.children.at(-1).textContent,'下载');
    assert.match(link.attributes['aria-label'],/^下载 /);
    assert.equal(link.href,href);
    assert.equal(link.rel,'noreferrer');
    assert.equal(link.download,file.name);
    assert.equal(link.onclick,undefined);
  }
  page.files = [];
  await page.socket.onmessage();
  assert.match(files.children[0].textContent,/等待/);
  assert.equal(tabs.children.length,2);
});

test('menu and double-click preview text and images without saving or sharing credentials',async () => {
  const page = receiver(1);
  const text = '<img src=x onerror=alert(1)>\n你好';
  const png = Buffer.from('89504e470d0a1a0a','hex');
  const url = 'http://192.168.0.5:9876/lan/abc/get/xyz';
  page.files = [{...file,size:Buffer.byteLength(text)},
                {...file,id:'xyz',name:'photo.bin',textFile:false,imageFile:true,url,size:png.length}];
  await settle();
  const {files,preview,previewTitle,previewBody,previewClose} = page.elements;
  let requests = 0;
  page.fetch = async (path,options) => {
    assert.equal(path,requests++ ? url : '/s/key/get/abc');
    assert.equal(options.headers,undefined);
    assert.equal(options.credentials,'omit');
    assert.equal(options.redirect,'error');
    const bytes = path===url ? png : Buffer.from(text);
    return new Response(bytes,{headers:{'Content-Length':bytes.length}});
  };
  const [first,second] = files.children;
  await first.children[3].children[1].onclick();
  assert.equal(preview.open,true);
  assert.equal(previewTitle.textContent,file.name);
  assert.equal(page.elements.previewOrigin.textContent,'远程文件 · 网络访问');
  assert.equal(previewBody.children[0].tag,'pre');
  assert.equal(previewBody.children[0].textContent,text);
  previewClose.onclick();
  assert.equal(preview.open,false);
  assert.equal(previewBody.children.length,0);
  await second.ondblclick({target:{closest:()=>true}});
  assert.equal(requests,1);
  await second.ondblclick({target:{closest:()=>false}});
  const picture = previewBody.children[0];
  assert.equal(picture.tag,'img');
  assert.match(picture.src,/^blob:/);
  assert.equal(requests,2);
  previewClose.onclick();
});

test('wheel deltas move the receiver and nested panes directly, leaving zoom to the browser',async () => {
  const page = receiver(1,{maxTouchPoints:0});
  await settle();
  const root = page.document.scrollingElement = {scrollTop:0,scrollLeft:0,clientHeight:720};
  const view = Object.assign(page.elements.previewBody,{
    scrollTop:0,scrollLeft:0,clientHeight:300,clientWidth:400,scrollHeight:700,scrollWidth:800
  });
  const wheel = (target,options) => {
    let prevented = false;
    page.events.wheel({target:{closest:()=>target},cancelable:true,deltaMode:0,deltaX:0,deltaY:10,
      preventDefault:()=>{prevented=true;},...options});
    return prevented;
  };
  assert.ok(wheel(null,{deltaMode:2,deltaY:1}));
  assert.equal(root.scrollTop,720);
  assert.ok(wheel(view,{deltaMode:1,deltaY:3}));
  assert.ok(wheel(view,{deltaX:2,deltaY:9}));
  assert.ok(wheel(view,{shiftKey:true}));
  assert.deepEqual([view.scrollLeft,view.scrollTop],[12,81]);
  assert.ok(wheel(page.elements.previewFrame,{altKey:true,deltaY:2,deltaMode:1}));
  assert.deepEqual([view.scrollLeft,view.scrollTop],[60,81]);
  assert.ok(wheel(view,{altKey:true,deltaX:-48,deltaY:0}));
  assert.equal(wheel(view,{ctrlKey:true}),false);
  assert.equal(wheel(view,{cancelable:false}),false);
  for (const nested of [page.elements.transfers,page.elements.readerList]) {
    Object.assign(nested,{scrollTop:0,scrollHeight:500,clientHeight:80});
    assert.ok(wheel(nested,{deltaY:34}));
    assert.equal(nested.scrollTop,34);
  }
  const grid = {scrollTop:0,scrollLeft:0,scrollWidth:800,clientWidth:400};
  const input = {matches:q => q==='.grid textarea',closest:q => q==='.grid' && grid,
    scrollTop:0,clientHeight:24,scrollHeight:24};
  assert.ok(wheel(input,{deltaY:16}));
  assert.ok(wheel(input,{altKey:true,deltaY:28}));
  assert.deepEqual([grid.scrollTop,grid.scrollLeft],[16,28]);
  assert.equal(root.scrollTop,720);
  assert.deepEqual([view.scrollLeft,view.scrollTop],[12,81]);
});

test('Ctrl+wheel zooms around the pointer, drag pans and closing removes handlers',async () => {
  const page = receiver(1,{maxTouchPoints:0});
  await settle();
  const {previewBody:view,previewClose,zoomFit,zoomIn,imageTools} = page.elements;
  const png = Buffer.from('89504e470d0a1a0a','hex');
  page.fetch = async () => new Response(png,{headers:{'Content-Length':png.length}});
  await page.showPreview({...file,size:png.length});
  const picture = view.children[0];
  Object.assign(view,{offsetWidth:400,offsetHeight:300,clientWidth:400,clientHeight:300,
    getBoundingClientRect:()=>({left:10,top:20})});
  Object.assign(picture,{naturalWidth:800,naturalHeight:600,
    getBoundingClientRect:()=>({left:10-view.scrollLeft,top:20-view.scrollTop,
      width:parseInt(picture.style.width),height:parseInt(picture.style.height)}),
    setPointerCapture:id=>assert.equal(id,7)});
  assert.equal(page.elements.previewMediaStatus.hidden,false);
  picture.onload();
  assert.equal(page.elements.previewMediaStatus.hidden,true);
  assert.equal(imageTools.hidden,false);
  assert.equal(picture.style.width,'400px');
  let prevented = false;
  const wheel = {clientX:110,clientY:120,deltaY:-100,preventDefault:()=>{prevented=true;}};
  view.listeners.wheel(wheel);
  assert.equal(prevented,false);
  view.listeners.wheel({...wheel,ctrlKey:true});
  assert.equal(prevented,true);
  assert.equal(picture.style.width,'480px');
  assert.deepEqual([view.scrollLeft,view.scrollTop],[20,20]);
  assert.equal(picture.style.touchAction,'');
  const press = {button:0,pointerId:7,clientX:100,clientY:100};
  picture.onpointerdown({...press,pointerType:'touch'});
  picture.onpointermove({pointerId:7,clientX:90,clientY:80});
  assert.deepEqual([view.scrollLeft,view.scrollTop],[20,20]);
  picture.onpointerdown({...press,pointerType:'mouse'});
  picture.onpointermove({pointerId:7,clientX:90,clientY:80});
  assert.deepEqual([view.scrollLeft,view.scrollTop],[30,40]);
  picture.onpointerup({pointerId:7});
  picture.onpointermove({pointerId:7,clientX:80,clientY:60});
  assert.deepEqual([view.scrollLeft,view.scrollTop],[30,40]);
  page.navigator.maxTouchPoints = 5;
  zoomFit.listeners.click();
  assert.deepEqual([view.scrollLeft,view.scrollTop],[0,0]);
  assert.equal(picture.style.touchAction,'');
  zoomIn.listeners.click();
  assert.equal(picture.style.width,'480px');
  assert.equal(picture.style.touchAction,'none');
  picture.onpointerdown({...press,pointerType:'touch'});
  picture.onpointermove({pointerId:7,clientX:90,clientY:80});
  picture.onpointercancel({pointerId:7});
  picture.onpointermove({pointerId:7,clientX:50,clientY:50});
  assert.deepEqual([view.scrollLeft,view.scrollTop],[50,50]);
  picture.onpointerdown({...press,pointerType:'mouse'});
  picture.onpointermove({pointerId:7,clientX:110,clientY:110});
  picture.onlostpointercapture({pointerId:7});
  assert.deepEqual([view.scrollLeft,view.scrollTop],[40,40]);
  previewClose.onclick();
  assert.equal(view.listeners.wheel,undefined);
  assert.equal(imageTools.hidden,true);
});

function servePreview(data,options) {
  const range = options?.headers?.Range;
  if (!range) return new Response(data,{headers:{'Content-Length':data.length}});
  const [first,last] = range.slice(6).split('-').map(Number);
  return new Response(data.subarray(first,last+1),{status:206,headers:{
    'Content-Length':last-first+1,'Content-Range':'bytes '+first+'-'+last+'/'+data.length
  }});
}

test('external notes have a read-only preview, full copy and download without Save As',async () => {
  let copied;
  const page = receiver(1,{clipboard:{writeText:async value=>{copied=value;}}});
  const short = '<b>便签</b>  \n下一行', long = '长便签'.repeat(25000);
  page.files = [{...file,note:short,size:Buffer.byteLength(short)},
                {...file,id:'long',note:long.slice(0,64),size:Buffer.byteLength(long)}];
  await settle();
  const {files,previewCopy,preview,previewBody,previewSave,previewClose} = page.elements;
  const [first,second] = files.children;
  assert.equal(first.children[0].children[0].textContent,'<b>便签</b> 下一行');
  await first.children[1].onclick();
  assert.equal(copied,short);
  assert.match(second.children[0].children[0].textContent,/…$/);
  page.fetch = async (_,options) => servePreview(Buffer.from(long),options);
  await second.children[1].onclick();
  assert.equal(copied,long);
  assert.ok(!preview.open);
  assert.equal(second.children[2].download,file.name);
  assert.equal(second.children[3].children.length,2);
  await second.children[3].children[1].onclick();
  assert.equal(previewBody.children[0].tag,'pre');
  assert.equal(previewBody.children[0].textContent,long.slice(0,Math.floor(16384/3)));
  assert.ok(previewSave.hidden && !previewSave.onclick);
  copied = '';
  await previewCopy.onclick();
  assert.equal(copied,long);
  previewClose.onclick();
  assert.ok(!preview.open);
});

test('image notes copy PNG bytes from the list when the browser supports images',async () => {
  let copied;
  const page = receiver(1,{clipboard:{write:async ([item])=>{ copied=await item['image/png']; }}});
  page.ClipboardItem = class { constructor(data) { Object.assign(this,data); } };
  const png = Buffer.from('89504e470d0a1a0a','hex');
  page.files = [{...file,name:'截图.png',size:png.length,imageFile:true,imageNote:true}];
  await settle();
  page.fetch = async (_,options) => servePreview(png,options);
  await page.elements.files.children[0].children[1].onclick();
  assert.equal(copied.type,'image/png');
  assert.deepEqual(Buffer.from(await copied.arrayBuffer()),png);
});

test('copy text from a list with one click and never open a preview',async () => {
  let copied;
  const page = receiver(1,{clipboard:{writeText:async value=>{copied=value;}}});
  const content = '🌿  文本\r\n'.repeat(10000);
  const data = Buffer.from('\ufeff'+content,'utf16le');
  page.files = [{...file,name:'sample',textFile:true,size:data.length},{...file,textFile:false}];
  await settle();
  const [first,second] = page.elements.files.children;
  assert.equal(second.children.length,2);
  assert.equal(second.ondblclick,undefined);
  page.fetch = async () => new Response(data,{headers:{'Content-Length':data.length}});
  await first.children[1].onclick();
  assert.equal(first.children[1].children.at(-1).textContent,'已复制');
  assert.equal(first.children[1].attributes['data-feedback'],'已复制');
  assert.equal(copied,content);
  assert.ok(!page.elements.preview.open);
});

test('audio uses seekable media playback without the video overlay', async () => {
  const page = receiver(1);
  page.files = [{...file,name:'recording.bin',audioType:'audio/mp4',size:2**32}];
  await settle();
  const {files,previewBody,videoResume,previewClose} = page.elements;
  const create = page.document.createElement;
  page.document.createElement = tag => {
    const element = create(tag);
    if (tag==='audio') Object.assign(element,{
      async play() { this.started = true; this.onplaying(); },
      pause() { this.paused = true; }, load() { this.stopped = true; }
    });
    return element;
  };
  await files.children[0].ondblclick({target:{closest:()=>false}});
  const audio = previewBody.children.at(-1);
  assert.equal(audio.tag,'audio');
  assert.ok(audio.started && audio.controls);
  assert.equal(audio.src,'/s/key/get/abc?play=1');
  audio.paused = true;
  audio.onpause();
  assert.ok(videoResume.hidden);
  previewClose.onclick();
  assert.ok(audio.stopped);
  for (const name of ['a.MP3','a.ogg','a.wav','a.flac','test.m4a','voice.aac','clip.opus'])
    assert.ok(page.isAudio({name}));
  assert.ok(!page.isAudio({name:'a.mp3',audioType:''}));
  for (const [header,expected] of [['RIFF....WAVE','wav'],['....ftypM4A ','m4a'],['OggS..OpusHead','ogg'],
    ['fLaC','flac'],['ID3\x04......','mp3'],['\xff\xf1\x50\x80','aac'],['#EXTM3U','']])
    assert.equal(page.audioFormat(Buffer.from(header,'latin1'),'file.bin'),expected);
});

test('PDF renders one page at a time, supports jumping and ignores late pages', async () => {
  const page = receiver(1);
  await settle();
  const {previewBody,previewNext,pdfNumber,previewPage} = page.elements;
  assert.ok(page.isPdf({name:'a.PDF'}) && page.isPdf({name:'a.bin',pdfFile:true}));
  assert.ok(!page.isPdf({name:'a.pdf',pdfFile:false}));
  const create = page.document.createElement;
  page.document.createElement = tag => Object.assign(create(tag),{getContext(){return {};}});
  previewBody.offsetWidth = previewBody.offsetHeight = 400;
  const pages = [], events = new AbortController();
  const doc = {numPages:3,async getPage(index) {
    pages.push(index);
    return {getViewport({scale}) {return {width:100*scale,height:200*scale};},
      render() {return {promise:Promise.resolve()};},cleanup(){}};
  }};
  let watcher;
  await page.pdfPages(doc,events.signal,()=>{},value=>{watcher?.abort();watcher=value;});
  assert.equal(previewBody.children[0].height,2560);
  assert.equal(previewPage.textContent,'/ 3');
  await previewNext.onclick();
  pdfNumber.value='1';
  await pdfNumber.onchange();
  assert.deepEqual(pages,[1,2,1]);
  const last = previewBody.children[0];
  const pending = previewNext.onclick();
  events.abort();
  await pending;
  assert.equal(previewBody.children[0],last);
});

test('TIFF decoder renders the first grayscale page without trusting huge dimensions', async () => {
  const page = receiver(1);
  const {decode} = await import('../vendor/tiff.min.mjs');
  const bytes = Buffer.from('49492a00080000000900'+
    '000103000100000002000000010103000100000001000000020103000100000008000000'+
    '03010300010000000100000006010300010000000100000011010400010000007a000000'+
    '150103000100000001000000160104000100000001000000170104000100000002000000'+
    '000000000aff','hex');
  const image = page.tiffPixels(decode,new Uint8Array(bytes));
  assert.deepEqual([...image.rgba],[10,10,10,255,255,255,255,255]);
  assert.throws(()=>page.tiffPixels(()=>[{width:65535,height:65535}],bytes));
});

test('large video previews stream directly, autoplay and stop on close',async () => {
  const page = receiver(1);
  const url = 'http://192.168.1.6:9876/lan/source/get/clip';
  page.files = [{...file,name:'clip.bin',videoType:'video/mp4',url,size:2**32},
                {...file,name:'old.WEBM',mine:true}];
  await settle();
  const {files,tabs,previewBody,previewClose,previewError} = page.elements;
  const create = page.document.createElement;
  let plays = 0;
  page.document.createElement = tag => {
    const element = create(tag);
    if (tag==='video') Object.assign(element,{
      async play() { if (++plays===2) throw {name:'NotAllowedError'}; },
      pause() { this.paused = true; },
      removeAttribute(name) { delete this[name]; },
      load() { this.released = !this.src; }
    });
    return element;
  };
  const row = files.children[0];
  assert.equal(row.children[1].href,url);
  await row.ondblclick({target:{closest:()=>false}});
  const video = previewBody.children[0];
  assert.equal(video.tag,'video');
  assert.equal(plays,1);
  assert.equal(video.src,url+'?play=1');
  assert.ok(video.controls && video.playsInline && video.crossOrigin==='anonymous');
  const status = page.elements.previewMediaStatus;
  assert.equal(status.textContent,'正在缓冲…');
  video.onplaying();
  assert.ok(status.hidden);
  video.onwaiting();
  assert.ok(!status.hidden);
  video.oncanplay();
  assert.ok(status.hidden);
  video.onseeking();
  assert.ok(!status.hidden);
  previewClose.onclick();
  assert.ok(video.paused && video.released && status.hidden);
  tabs.children[0].onclick();
  await files.children[0].children.at(-1).children[1].onclick();
  const legacy = previewBody.children[0];
  video.onwaiting();
  assert.ok(status.hidden,'late events cannot restart buffering after autoplay was denied');
  assert.equal(legacy.src,'/s/key/get/abc?play=1');
  assert.match(previewError.textContent,/点击播放/);
  legacy.onplaying();
  assert.equal(previewError.textContent,'');
  legacy.onerror();
  assert.match(previewError.textContent,/无法播放/);
  previewClose.onclick();
  assert.ok(legacy.paused && legacy.released);
});

test('only a double click toggles the picture and a single center click resumes',async () => {
  const page = receiver(1);
  await settle();
  const {previewBody,videoResume,previewClose} = page.elements;
  const create = page.document.createElement;
  page.document.createElement = tag => {
    const item = create(tag);
    if (tag==='video') Object.assign(item,{
      paused:true,readyState:4,
      async play() { this.paused = false; this.onplay(); this.onplaying(); },
      pause() { this.paused = true; this.onpause(); },
      load() {}
    });
    return item;
  };
  await page.showPreview({...file,name:'demo.mp4',videoType:'video/mp4'});
  const video = previewBody.children[0];
  const click = {preventDefault() { this.prevented = true; }};
  video.onclick(click);
  assert.ok(click.prevented && !video.paused && videoResume.hidden);
  video.ondblclick(click);
  assert.ok(video.paused && !videoResume.hidden);
  video.onclick(click);
  assert.ok(video.paused && !videoResume.hidden);
  await videoResume.onclick();
  assert.ok(!video.paused && videoResume.hidden);
  video.pause();
  await video.ondblclick(click);
  assert.ok(!video.paused && videoResume.hidden);
  video.pause();
  video.onseeking();
  assert.ok(videoResume.hidden);
  video.onseeked();
  assert.ok(!videoResume.hidden);
  video.ended = true;
  video.onended();
  assert.ok(videoResume.hidden);
  previewClose.onclick();
  video.onpause();
  assert.ok(videoResume.hidden && !videoResume.onclick);
});

test('binary rows never register double-click or show a preview menu',async () => {
  const page = receiver(1);
  page.files = [{...file,name:'archive.zip'},{...file,name:'binary.gif',textFile:false,imageFile:false},
                {...file,name:'binary.mp4',mine:true,videoType:''},{...file,name:'legacy.gif'}];
  await settle();
  const {files,tabs} = page.elements;
  const binary = row => {
    assert.equal(row.ondblclick,undefined);
    assert.equal(row.children.length,2);
    assert.ok(!row.children.some(c => c.tag==='details'));
  };
  binary(files.children[0]);
  binary(files.children[1]);
  assert.equal(typeof files.children[2].ondblclick,'function');
  tabs.children[0].onclick();
  binary(files.children[0]);
});

test('the browser edits its own note and exports a separate copy without replacing the share',async () => {
  const page = receiver(1);
  await settle();
  let saved, localId, download;
  const content = 'original';
  page.fetch = async path => path.endsWith('/files') ?
    {ok:true,json:async () => ({uploads:true,files:page.files,host:'pc'})} :
    new Response(saved,{headers:{'Content-Length':saved.size}});
  await page.refresh();
  page.send = async (blob,id,note,replace) => {
    if (localId) {
      assert.equal(id,localId);
      assert.equal(replace.sha256,page.files[0].sha256);
    }
    saved = blob;
    localId = id;
    page.files = [{...file,name:blob.name,size:blob.size,mine:true,note:note ? await blob.text() : '',
      textFile:true,sha256:'hash'+blob.size}];
    return file.id;
  };
  await page.upload({files:[new File([content],'note.txt')],note:true});
  await settle();
  await page.showPreview(page.files[0]);
  const {previewBody,previewSave,files} = page.elements;
  const editor = previewBody.children[0];
  assert.equal(editor.tag,'textarea');
  assert.equal(editor.wrap,'off');
  editor.value = '修改后的文字\n换行';
  editor.oninput();
  page.elements.previewClose.onclick();
  assert.ok(page.elements.editWarning.open);
  assert.equal(page.elements.acceptEditWarning.attributes['data-protection'],'danger');
  page.elements.cancelEditWarning.onclick();
  assert.ok(!page.elements.editWarning.open);
  assert.ok(page.elements.preview.open);
  assert.equal(previewSave.textContent,'保存');
  await previewSave.onclick();
  await settle();
  assert.equal(await saved.text(),editor.value);
  const original = page.files[0];
  page.prompt = () => 'export.txt';
  page.downloadFile = blob => { download=blob; };
  await files.children[0].children.at(-1).children[2].onclick();
  await settle();
  assert.equal(download.name,'export.txt');
  assert.equal(await download.text(),editor.value);
  assert.equal(page.files[0],original);
  assert.equal(page.files[0].note,editor.value);
  assert.equal(files.children[0].children[0].children[0].textContent,'修改后的文字 换行');
});

test('markup opens as source and renders offline without replacing the source or pager',async () => {
  let copied, requests = 0;
  const page = receiver(1,{clipboard:{writeText:async value=>{copied=value;}}});
  await settle();
  const {previewSourceTab:source,previewRenderedTab:render,previewRendered:panel,
    previewModes,previewBody,previewFrame,previewNext,previewCopy,previewPager,previewClose} = page.elements;
  async function open(name,text) {
    const data = Buffer.from(text);
    page.fetch = async () => {
      ++requests;
      return new Response(data,{headers:{'Content-Length':data.length}});
    };
    await page.showPreview({...file,name,size:data.length});
    assert.equal(previewFrame.hidden,false);
    assert.equal(previewModes.attributes['data-view'],undefined);
    assert.equal(panel.hidden,true);
    assert.equal(panel.children.length,0);
  }
  const markdown = '# Title\n\n- **First**\n\n'+'line\n'.repeat(13200)+'## Last page';
  await open('guide.Markdown',markdown);
  assert.equal(previewModes.hidden,false);
  assert.equal(source.attributes['aria-selected'],'true');
  const firstPage = markdown.split('\n').slice(0,2048).join('\n')+'\n';
  assert.equal(previewBody.children[0].textContent,firstPage);
  previewNext.onclick();
  previewBody.scrollTop = 60;
  render.onclick();
  assert.equal(previewModes.attributes['data-view'],'rendered');
  assert.equal(previewFrame.hidden,true);
  assert.equal(previewPager.hidden,true);
  assert.equal(panel.hidden,false);
  const frame = panel.children[0];
  assert.equal(panel.attributes['aria-busy'],'true');
  frame.listeners.load();
  assert.equal(panel.attributes['aria-busy'],undefined);
  assert.equal(frame.tag,'iframe');
  assert.equal(frame.attributes.sandbox,'');
  assert.match(frame.srcdoc,/<h1>Title<\/h1>/);
  assert.match(frame.srcdoc,/<strong>First<\/strong>/);
  assert.match(frame.srcdoc,/<h2>Last page<\/h2>/);
  await previewCopy.onclick();
  assert.equal(copied,markdown);
  source.onclick();
  assert.equal(previewModes.attributes['data-view'],'source');
  render.onclick();
  assert.equal(panel.children[0],frame);
  source.onclick();
  assert.equal(previewPager.hidden,false);
  assert.equal(previewBody.scrollTop,60);
  assert.equal(previewBody.children[0].textContent,markdown.slice(firstPage.length,firstPage.length+2048*5));
  assert.equal(requests,1);

  const html = '<h1>Preview</h1><script>throw Error()</script><img src="https://example.org/image">';
  await open('page.HTM',html);
  assert.equal(source.attributes['aria-selected'],'true');
  assert.equal(previewBody.children[0].textContent,html);
  render.onclick();
  const isolated = panel.children[0];
  assert.equal(isolated.attributes.sandbox,'');
  assert.equal(isolated.referrerPolicy,'no-referrer');
  assert.match(isolated.srcdoc,/default-src 'none'/);
  assert.ok(isolated.srcdoc.endsWith(html));
  await open('icon.svg','<svg xmlns="http://www.w3.org/2000/svg"/>');
  render.onclick();
  assert.equal(panel.children[0].tag,'img');
  assert.match(panel.children[0].src,/^blob:/);
  previewClose.onclick();
  assert.equal(panel.children.length,0);
  assert.equal(render.onclick,null);
  await open('log.txt',html);
  assert.equal(previewModes.hidden,true);
  assert.equal(requests,4);
});

test('read-only tables escape file data and fall back to source on invalid input',async () => {
  const page = receiver(1);
  await settle();
  const {previewRenderedTab,previewRendered,previewBody,previewError,previewFrame} = page.elements;
  async function render(name,text) {
    const data = Buffer.from(text);
    page.fetch = async () => new Response(data,{headers:{'Content-Length':data.length}});
    await page.showPreview({...file,name,size:data.length,textFile:true});
    assert.equal(previewBody.children[0].textContent,text);
    previewRenderedTab.onclick();
    return previewRendered.children[0]?.srcdoc;
  }
  const csv = await render('sample.CSV','name,value\r\n"a,b","one\n""two"""\r\n<b>,=1+1\r\n');
  assert.match(csv,/a,b<\/td>/);
  assert.match(csv,/one<br>"two"/);
  assert.match(csv,/&lt;b&gt;/);
  assert.match(csv,/=1\+1/);
  assert.equal((csv.match(/<tr>/g)||[]).length,3);
  assert.match(await render('data.tsv','A\tB\n1\t2'),/<th[^>]*>B<\/th>/);
  for (const [name,text] of [['bad.csv','a,"open'],['wide.tsv','a\t'.repeat(130)]]) {
    assert.equal(await render(name,text),undefined);
    assert.ok(!previewFrame.hidden && previewError.textContent.includes('纯文本'));
  }
});

test('code has one highlighted source view, retains incomplete input and never creates HTML from code',async () => {
  const page = receiver(1);
  await settle();
  const {previewModes,previewBody,previewSave,previewRenderedTab} = page.elements;
  for (const [name,text] of [
    ['file.json','{"id":9007199254740993,"id":1e-4,"tag":"<script>"}'],
    ['records.jsonl','{"x":1}\n{"y":2}'],['bad.ndjson','{"key":'],
    ['sample.ts','const items = [42]; // <img>'],['config.yaml','enable: true'],
    ['app.py','def main():\n  return "ok"'],['query.sql','SELECT 1 FROM records']
  ]) {
    const data = Buffer.from(text);
    page.fetch = async () => new Response(data,{headers:{'Content-Length':data.length}});
    await page.showPreview({...file,name,textFile:true,size:data.length});
    assert.ok(previewModes.hidden && !previewRenderedTab.onclick && previewSave.hidden);
    const pre = previewBody.children[0];
    assert.equal(pre.textContent,text);
    assert.ok(pre.children.some(n => n.className?.startsWith('syntax')));
    assert.ok(pre.children.every(n => typeof n==='string' || n.tag==='span'));
    await page.showPreview({...file,name,mine:true,textFile:true,size:data.length});
    const [overlay,editor] = previewBody.children;
    assert.ok(previewModes.hidden && !previewSave.hidden && previewSave.disabled);
    assert.equal(editor.value,text);
    editor.value += ' 42';
    editor.oninput();
    assert.equal(overlay.textContent,editor.value+'\n');
    assert.ok(!previewSave.disabled);
    editor.scrollLeft = 75;
    editor.onscroll();
    assert.equal(overlay.scrollLeft,75);
    editor.value = text;
    editor.oninput();
    assert.ok(previewSave.disabled);
  }
});

test('table selection, editing and line breaks are separate actions',async () => {
  const page = receiver(1);
  await settle();
  const text = 'name,value\r\nx,abc\r\n';
  page.fetch = async () => new Response(text,{headers:{'Content-Length':text.length}});
  await page.showPreview({...file,name:'rows.csv',mine:true,textFile:true,size:text.length});
  const {previewRendered,previewSourceTab,previewBody,previewSave,preview} = page.elements;
  const cell = previewRendered.children[0].children[0].children[1].children[1];
  cell.onclick();
  assert.ok(previewSave.disabled && !cell.children.length);
  cell.ondblclick();
  const input = cell.children[0];
  input.selectionStart = 1;
  input.selectionEnd = 2;
  input.setRangeText = (value,start,end,mode) => {
    assert.equal(mode,'end');
    input.value = input.value.slice(0,start)+value+input.value.slice(end);
  };
  let prevented = 0;
  const key = {key:'Enter',preventDefault(){++prevented;}};
  input.onkeydown({...key,altKey:true});
  assert.equal(input.value,'a\nc');
  assert.ok(!previewSave.disabled && cell.children[0]===input);
  input.onkeydown(key);
  assert.equal(prevented,2);
  assert.ok(preview.open && !cell.children.length && !previewSave.disabled);
  assert.equal(cell.textContent,'a\nc');
  cell.onkeydown({...key,key:'F2'});
  assert.equal(cell.children[0].value,'a\nc');
  cell.children[0].onblur();
  previewSourceTab.onclick();
  assert.equal(previewBody.children[0].value.replace(/\r/g,''),'name,value\nx,"a\nc"\n');
});

test('editable TSV keeps mixed endings, ragged fields and source pages after a cell is cleared',async () => {
  const page = receiver(1);
  await settle();
  const {previewRendered,previewSourceTab,previewNext,previewBody,previewSave,preview} = page.elements;
  const original = 'a\tb\r\n1\t"first\nlast"\r\n2\r\n'+'x\t02\r\n'.repeat(2049);
  const data = Buffer.from(original);
  page.fetch = async () => new Response(data,{headers:{'Content-Length':data.length}});
  await page.showPreview({...file,name:'rows.tsv',mine:true,textFile:true,size:data.length});
  const rows = previewRendered.children[0].children[0].children;
  function set(row,value) {
    const cell = rows[row].children[1];
    cell.ondblclick();
    const input = cell.children[0];
    input.value = value;
    input.oninput();
    input.onblur();
  }
  set(1,'');
  set(2,'x\t"y"');
  previewSourceTab.onclick();
  previewNext.onclick();
  assert.ok(previewBody.children[0].value.endsWith('x\t02\r\n'));
  let saved;
  page.upload = async input => { saved = input.files[0]; return true; };
  assert.ok(!previewSave.disabled);
  preview.onkeydown({key:'s',ctrlKey:true,preventDefault() {}});
  await settle();
  assert.equal(await saved.text(),original.replace('first\nlast','').replace('\n2\r\n','\n2\t"x\t""y"""\r\n'));
});

test('editable Markdown renders the latest draft and keeps unsaved text when switching views',async () => {
  const page = receiver(1);
  await settle();
  const {previewBody,previewRenderedTab,previewSourceTab,previewRendered,previewSave} = page.elements;
  page.fetch = async () => new Response('# old',{headers:{'Content-Length':5}});
  await page.showPreview({...file,name:'draft.md',size:5,textFile:true,mine:true});
  const editor = previewBody.children[0];
  for (const heading of ['first','second']) {
    editor.value = '# '+heading;
    editor.oninput();
    previewRenderedTab.onclick();
    assert.ok(previewRendered.children[0].srcdoc.includes('<h1>'+heading+'</h1>'));
    previewSourceTab.onclick();
    assert.equal(editor.value,'# '+heading);
    assert.ok(!previewSave.disabled);
  }
});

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

test('count badges, exact totals and 50-item pages stay independent across updates',async () => {
  const page = receiver(1);
  const rows = Array.from({length:101},(_,i) => ({...file,id:String(i)}));
  page.files = [...rows,...rows.slice(0,51).map(f=>({...f,mine:true,id:'mine-'+f.id}))];
  await settle();
  const {files,tabs,pager} = page.elements;
  const first = () => files.children[0].children[2];
  const count = () => tabs.children[1].children[0]?.textContent;
  assert.equal(count(),'99+');
  assert.equal(tabs.children[1].title,'共 101 项');
  assert.equal(pager.children[0].textContent,'共 101 项');
  assert.equal(files.children.length,50);
  assert.equal(pager.children[1].disabled,true);
  assert.equal(first().href,'/s/key/get/0');
  pager.children[3].onclick();
  assert.equal(first().href,'/s/key/get/50');
  assert.equal(files.children.length,50);
  pager.children[3].onclick();
  assert.equal(files.children.length,1);
  assert.equal(first().href,'/s/key/get/100');
  assert.equal(pager.children[3].disabled,true);
  tabs.children[0].onclick();
  assert.equal(files.children.length,50);
  pager.children[3].onclick();
  assert.equal(files.children.length,1);
  assert.equal(first().title,'取消分享');
  tabs.children[1].onclick();
  assert.equal(pager.children[2].textContent,'3 / 3');
  page.files = rows.slice(0,100);
  await page.socket.onmessage();
  assert.equal(count(),'99+');
  assert.equal(pager.children[0].textContent,'共 100 项');
  assert.equal(pager.children[2].textContent,'2 / 2');
  assert.equal(first().href,'/s/key/get/50');
  page.files = rows.slice(0,99);
  await page.socket.onmessage();
  assert.equal(count(),'99');
  assert.equal(files.children.length,49);
  pager.children[1].onclick();
  assert.equal(first().href,'/s/key/get/0');
  page.files = rows.slice(0,50);
  await page.socket.onmessage();
  assert.equal(pager.hidden,true);
  assert.equal(files.children.length,50);
  page.files = [];
  await page.socket.onmessage();
  assert.equal(count(),undefined);
});

test('the web client sends files above the former size and total limits',async () => {
  const page = receiver(1);
  await settle();
  const sent = [];
  page.send = async file => { sent.push(file.size); return 'item'+sent.length; };
  page.storeShare = async () => {};
  const sizes = [256*1024**2+1,1024**3+1];
  await page.upload({files:sizes.map(size => ({size,name:size+'.bin'}))});
  assert.deepEqual(sent,sizes);
  assert.equal(page.elements.message.textContent,'');
  assert.doesNotMatch(page.elements.hint.textContent,/256|1 GiB/);
});

test('one unshare button for local files, even with new uploads disabled',async () => {
  const page = receiver(1);
  await settle();
  let removed = false;
  page.fetch = async (path,options) => {
    if (path==='/s/key/remove/abc') {
      assert.equal(options.method,'POST');
      assert.match(options.headers['X-Riwo-Client'],/^[0-9a-f]{32}$/);
      removed = true;
      return {ok:true};
    }
    assert.equal(path,'/s/key/files');
    return {ok:true,json:async () => ({uploads:false,files:removed ? [] : [{...file,mine:true}]})};
  };
  await page.socket.onmessage();
  assert.equal(page.elements.choices.hidden,true);
  assert.equal(page.elements.hint.textContent,'此链接仅支持下载。');
  page.elements.tabs.children[0].onclick();
  const row = page.elements.files.children[0];
  assert.equal(row.children.length,4);
  assert.equal(row.children[3].children[1].textContent,'在线查看');
  assert.equal(row.oncontextmenu,undefined);
  const unshare = row.children[2];
  assert.equal(unshare.tag,'button');
  assert.equal(unshare.title,'取消分享');
  assert.equal(unshare.children[0].tag,'svg');
  await unshare.onclick();
  await settle();
  assert.equal(removed,true);
  assert.match(page.elements.files.children[0].textContent,/暂无本机分享/);
});

test('repeated unshare joins the pending removal, permits retry and ignores a stale row',async () => {
  const page = receiver(1);
  await settle();
  const mine = {...file,mine:true};
  page.updateFiles([mine]);
  let posts = 0, finish;
  page.fetch = async (url,options) => {
    if (options.method!=='POST') return {ok:true,json:async () => ({files:[]})};
    ++posts;
    return new Promise(resolve => finish = resolve);
  };
  const burst = () => Promise.all(Array.from({length:20},() => page.unshare(mine)));
  const failed = burst();
  assert.equal(posts,1);
  finish({ok:false});
  await failed;
  const retried = burst();
  assert.equal(posts,2);
  finish({ok:true});
  await retried;
  await page.unshare(mine);
  assert.equal(posts,2);
});

test('manual refreshes share one request and a notification burst queues one fresh manifest',async () => {
  const page = receiver(1);
  await settle();
  let reads = 0, finish;
  page.fetch = async (_, {signal}) => {
    if (++reads===1) return new Promise(resolve => {
      finish = () => {
        assert.equal(signal.aborted,false);
        resolve({ok:true,json:async () => ({files:[],uploads:false})});
      };
    });
    return {ok:true,json:async () => ({files:[file],uploads:true})};
  };
  const clicks = Array.from({length:20},() => page.elements.refresh.onclick());
  assert.ok(clicks.every(task => task===clicks[0]));
  for (let i=0;i<20;++i) page.socket.onmessage();
  assert.equal(reads,1);
  finish();
  await Promise.all(clicks);
  assert.equal(reads,2);
  assert.equal(page.elements.files.children[0].className,'file');
  assert.equal(page.timers.size,1);
});

test('refresh works with uploads enabled and polling pauses in background', async () => {
  const page = receiver(1);
  await settle();
  assert.equal(page.elements.refresh.hidden, false);
  page.files = [file];
  page.elements.refresh.onclick();
  await settle();
  assert.equal(page.elements.files.children[0].className, 'file');
  page.document.hidden = true;
  page.events.visibilitychange();
  assert.equal(page.timers.size, 0);
  page.files = [];
  page.document.hidden = false;
  page.events.visibilitychange();
  await settle();
  assert.match(page.elements.files.children[0].textContent, /等待/);
});

test('a transient failure keeps existing links and retries the list', async () => {
  const page = receiver(1);
  await settle();
  page.files = [file];
  page.socket.onmessage();
  await settle();
  const row = page.elements.files.children[0];
  assert.equal(row.className, 'file');
  const fetch = page.fetch;
  page.fetch = async () => { throw Error('offline'); };
  page.socket.onmessage();
  await settle();
  assert.equal(page.elements.files.children[0], row);
  assert.equal(page.elements.choices.hidden, false);
  page.fetch = fetch;
  page.files = [];
  await page.tick();
  assert.match(page.elements.files.children[0].textContent, /等待/);
});

test('screen lock and Wi-Fi loss keep the last list until the receiver is online again', async () => {
  const page = receiver(1);
  page.files = [file];
  await settle();
  const {files,status} = page.elements;
  const row = files.children[0], fetch = page.fetch, old = page.socket;
  page.document.hidden = true;
  page.events.visibilitychange();
  page.fetch = async () => { throw Error('offline'); };
  old.readyState = 3;
  old.onclose();
  await settle();
  assert.equal(files.children[0],row);
  page.document.hidden = false;
  page.events.visibilitychange();
  await settle();
  assert.equal(files.children[0],row);
  assert.match(status.textContent,/重试/);
  assert.notEqual(page.socket,old);
  page.files = [{...file,name:'更新.txt'}];
  page.fetch = fetch;
  page.events.online();
  await settle();
  assert.equal(files.children[0].children[0].children[0].textContent,'更新.txt');
  assert.match(status.textContent,/已连接/);
  assert.equal(page.timers.size,1);
});

test('waking up renews a silent socket and restores only missing local shares without switching tabs', async () => {
  const page = receiver(1);
  await settle();
  let uploads = true;
  page.fetch = async () => ({ok:true,json:async () => ({host:'pc',files:page.files,uploads})});
  await page.refresh();
  const sent = [];
  page.send = async (blob,id) => {
    sent.push(id);
    page.files = [...page.files,{...file,name:blob.name,mine:true,id}];
    return id;
  };
  await page.upload({files:[new File(['aaa'],'a.txt'),new File(['bbb'],'b.txt')]});
  await settle();
  const old = page.socket;
  page.elements.tabs.children[1].onclick();
  page.document.hidden = true;
  page.events.visibilitychange();
  uploads = false;
  page.files = [file,page.files[1]];
  page.document.hidden = false;
  page.events.visibilitychange();
  await settle();
  assert.equal(old.readyState,3);
  assert.notEqual(page.socket,old);
  assert.equal(sent.length,2);
  uploads = true;
  await page.socket.onmessage();
  await settle();
  assert.deepEqual(sent,[sent[0],sent[1],sent[0]]);
  assert.equal(page.elements.tabs.children[1].attributes['aria-pressed'],'true');
  assert.equal(page.elements.tabs.children[0].children[0].textContent,'2');
  page.events.online();
  await settle();
  assert.equal(sent.length,3);
});

test('a suspended request cannot change the list after pagehide, and expired links do clear it', async () => {
  const page = receiver(1);
  page.files = [file];
  await settle();
  const row = page.elements.files.children[0];
  let complete;
  page.fetch = () => new Promise(resolve => complete = resolve);
  page.elements.refresh.onclick();
  page.events.pagehide();
  complete({ok:true,json:async () => ({files:[],uploads:true})});
  await settle();
  assert.equal(page.elements.files.children[0],row);
  assert.equal(page.timers.size,0);
  page.fetch = async () => ({ok:false,status:410});
  page.events.pageshow();
  await settle();
  assert.match(page.elements.status.textContent,/失效/);
  assert.match(page.elements.files.children[0].textContent,/等待/);
  assert.equal(page.timers.size,0);
});

test('resume or focus alone restarts HTTP polling even without a WebSocket', async () => {
  const page = receiver(1);
  await settle();
  page.WebSocket = undefined;
  page.events.freeze();
  page.files = [file];
  page.events.resume();
  await settle();
  assert.equal(page.elements.files.children[0].className,'file');
  page.document.hidden = true;
  page.events.visibilitychange();
  assert.equal(page.timers.size,0);
  page.document.hidden = false;
  page.files = [];
  page.events.focus();
  await settle();
  assert.match(page.elements.files.children[0].textContent,/等待/);
  assert.equal(page.timers.size,1);
});

test('a retry after network loss restores a local share even without browser lifecycle events', async () => {
  const page = receiver(1);
  await settle();
  const fetch = async () => ({ok:true,json:async () => ({host:'pc',files:page.files,uploads:true})});
  page.fetch = fetch;
  await page.refresh();
  let count = 0;
  page.send = async (blob,id) => {
    ++count;
    page.files = [{...file,mine:true,id}];
    return id;
  };
  await page.upload({files:[new File(['data'],file.name)]});
  await settle();
  const row = page.elements.files.children[0];
  page.fetch = async () => { throw Error('offline'); };
  await page.tick(15000);
  assert.equal(page.elements.files.children[0],row);
  page.files = [];
  page.fetch = fetch;
  await page.tick(5000);
  assert.equal(count,2);
  assert.equal(page.elements.files.children[0].className,'file');
  await page.tick(15000);
  assert.equal(count,2);
});

test('a late response cannot replace a newer list or cancel its timer', async () => {
  const page = receiver(1);
  await settle();
  const fetch = page.fetch;
  let complete;
  page.fetch = () => new Promise(resolve => complete = resolve);
  page.elements.refresh.onclick();
  page.fetch = fetch;
  page.files = [file];
  page.socket.onmessage();
  await settle();
  complete({ok:true, json:async () => ({files:[], uploads:false})});
  await settle();
  assert.equal(page.elements.files.children[0].className, 'file');
  assert.equal(page.timers.size, 1);
});

test('a stalled request times out and an expired link stops polling', async () => {
  const page = receiver(0);
  await settle();
  page.fetch = (_, {signal}) => new Promise((resolve, reject) =>
    signal.addEventListener('abort', () => reject(Error('timeout'))));
  page.elements.refresh.onclick();
  await page.tick();
  assert.match(page.elements.status.textContent, /重试/);
  page.fetch = async () => ({ok:false, status:404});
  await page.tick();
  assert.match(page.elements.status.textContent, /失效/);
  assert.equal(page.timers.size, 0);
});

test('upload speed spans parts, excludes the restored prefix and resets after pause and stop',async () => {
  const page = receiver(1);
  await settle();
  const chunk = 1024*1024;
  let xhr, offset = chunk;
  page.fetch = async url => ({ok:true,json:async () =>
    url.endsWith('/files') ? {files:[],uploads:true} : {offset}});
  page.XMLHttpRequest = class {
    upload = {};
    open() {}
    setRequestHeader() {}
    send() { xhr = this; }
    abort() { this.onabort(); this.onloadend(); }
    progress(loaded) { this.upload.onprogress({lengthComputable:true,loaded}); }
  };
  const pending = page.upload({files:[new File([new Uint8Array(3*chunk)],'upload.bin')]});
  await settle();
  const {uploadSpeed,percent,totalDownloadSpeed,pauseUpload,stop} = page.elements;
  xhr.progress(chunk/2);
  xhr.progress(chunk);
  xhr.status = 202;
  offset += chunk;
  xhr.responseText = String(offset);
  xhr.onload();
  xhr.onloadend();
  await settle();
  xhr.progress(chunk/4);
  page.now = 500;
  page.interval();
  assert.equal(uploadSpeed.textContent,'↑ 2.5 MiB/s');
  assert.equal(percent.textContent,'75% · 2.3 MiB / 3.0 MiB');
  assert.equal(totalDownloadSpeed.textContent,'');
  page.now = 1000;
  page.interval();
  assert.equal(uploadSpeed.textContent,'↑ 0 B/s');
  pauseUpload.onclick();
  await settle();
  assert.equal(uploadSpeed.textContent,'');
  assert.equal(page.interval,null);
  page.now = 8000;
  pauseUpload.onclick();
  await settle();
  xhr.progress(1024);
  page.now += 500;
  page.interval();
  assert.equal(uploadSpeed.textContent,'↑ 2.0 KiB/s');
  xhr.progress(chunk);
  assert.equal(percent.textContent,'等待电脑确认…');
  assert.equal(uploadSpeed.textContent,'');
  stop.onclick();
  assert.equal(await pending,false);
  assert.equal(page.interval,null);
});

test('protection colors distinguish an interruption from overwriting a newer share',async () => {
  const page = receiver(1);
  const {preview,previewBody,previewSave,editWarning,editWarningTitle,acceptEditWarning,cancelEditWarning,
    editConflict,forceEdit} = page.elements;
  const own = {...file,mine:true,textFile:true,name:'shared.txt'};
  page.fetch = async url => url.endsWith('/files') ?
    {ok:true,json:async()=>({host:'pc',uploads:true,files:[own]})} :
    new Response('test',{headers:{'Content-Length':4}});
  await page.refresh();
  await page.showPreview(own);
  const editor = previewBody.children[0];
  editor.value = 'draft';
  editor.oninput();
  const uploads = [];
  page.upload = async input => { uploads.push(input); return true; };
  page.socket.onmessage({data:JSON.stringify({type:'readers',id:own.id,rows:[
    {ip:'192.168.1.5',connections:2},{ip:'192.168.1.6',connections:0}
  ]})});
  await previewSave.onclick();
  assert.ok(editWarning.open);
  assert.match(editWarningTitle.textContent,/1 个节点正在访问.*中断访问/);
  assert.equal(acceptEditWarning.attributes['data-protection'],'warning');
  cancelEditWarning.onclick();
  assert.ok(preview.open && !editWarning.open);
  assert.equal(uploads.length,0);
  await previewSave.onclick();
  page.updateFiles([{...own,sha256:'new'}]);
  assert.ok(editWarning.open && !editConflict.open);
  await acceptEditWarning.onclick();
  assert.ok(editConflict.open && !editWarning.open);
  assert.equal(uploads.length,0);
  await forceEdit.onclick();
  assert.ok(editWarning.open);
  assert.equal(acceptEditWarning.attributes['data-protection'],'danger');
  await acceptEditWarning.onclick();
  assert.equal(uploads.length,1);
  assert.equal(uploads[0].replace.sha256,'new');
  assert.equal(await uploads[0].files[0].text(),'draft');
  assert.ok(!preview.open && !editWarning.open);

  page.updateFiles([own]);
  await page.showPreview(own);
  const next = previewBody.children[0];
  next.value = 'keep';
  next.oninput();
  await previewSave.onclick();
  page.updateFiles([]);
  await acceptEditWarning.onclick();
  assert.ok(preview.open && !editWarning.open);
  assert.equal(next.value,'keep');
  assert.equal(uploads.length,1);
  assert.match(page.elements.previewError.textContent,/分享已失效/);
  page.elements.previewClose.onclick();
  acceptEditWarning.onclick();
  assert.ok(!preview.open && !editWarning.open);
});

test('an externally changed shared draft offers reload or force save and marks only actual edits',async () => {
  const page = receiver(1);
  const {previewBody,previewSave,editStar,editConflict,reloadEdit,forceEdit} = page.elements;
  let disk = 'first';
  const row = () => ({...file,host:'pc',name:'a.json',mine:true,textFile:true,sha256:disk,size:disk.length});
  page.fetch = async url => url.endsWith('/files') ?
    {ok:true,json:async()=>({host:'pc',uploads:true,files:[row()]})} :
    new Response(disk,{headers:{'Content-Length':disk.length}});
  await page.refresh();
  await page.showPreview(row());
  const change = text => {
    const editor = previewBody.children.find(child => child.tag==='textarea');
    editor.value = text;
    editor.oninput();
  };
  change('draft');
  assert.equal(editStar.hidden,false);
  change('first');
  assert.equal(editStar.hidden,true);
  assert.equal(previewSave.disabled,true);
  change('draft');
  disk = 'other';
  page.updateFiles([row()]);
  assert.ok(editConflict.open);
  await reloadEdit.onclick();
  assert.equal(previewBody.children.find(child => child.tag==='textarea').value,disk);
  assert.equal(editStar.hidden,true);
  change('keep this');
  disk = 'newer';
  page.updateFiles([row()]);
  assert.ok(editConflict.open);
  let sent;
  page.upload = async input => { sent = input; return true; };
  await forceEdit.onclick();
  assert.equal(sent.replace.sha256,'newer');
  assert.equal(await sent.files[0].text(),'keep this');
});

test('owned CSV edits preserve source formatting and serve only the current content',async () => {
  const page = receiver(1);
  const sent = [], posts = [];
  page.socket.send = message => sent.push(message);
  const id = 'w'.repeat(24), request = 'r'.repeat(24);
  page.fetch = async (url,options) => {
    if (url.endsWith('/files'))
      return {ok:true,json:async () => ({host:'pc',onDemand:true,uploads:true,files:page.files})};
    assert.equal(url,'/s/key/publish');
    const meta = JSON.parse(options.body);
    posts.push(meta);
    page.files = [{...meta,id,host:'pc',mine:true,onDemand:true,textFile:meta.text}];
    return {status:201,text:async () => id};
  };
  await page.refresh();
  const first = '\ufeffA,B\r\n1,2\r\n';
  assert.equal(await page.upload({files:[new File([first],'table.csv')]}),true);
  await settle();
  await page.showPreview(page.files[0]);
  const {previewBody,previewSave,previewSourceTab,previewRenderedTab,previewRendered,previewFrame} = page.elements;
  assert.equal(page.elements.previewOrigin.textContent,'本机分享');
  assert.equal(previewSave.textContent,'保存到分享');
  assert.ok(previewFrame.hidden && previewSave.disabled);
  function changeCell(row,col,value) {
    const cell = previewRendered.children[0].children[0].children[row].children[col];
    cell.onclick();
    assert.equal(cell.children.length,0);
    cell.ondblclick();
    const input = cell.children[0];
    input.value = value;
    input.oninput();
    let prevented = false;
    const enter = {key:'Enter',preventDefault() { prevented = true; }};
    input.onkeydown({...enter,isComposing:true});
    assert.ok(!prevented && cell.children[0]===input);
    input.onkeydown(enter);
    assert.ok(prevented);
    assert.equal(cell.children.length,0);
    assert.equal(cell.textContent,value);
  }
  changeCell(1,0,'one,"two"');
  assert.ok(!previewSave.disabled);
  changeCell(1,0,'1');
  assert.ok(previewSave.disabled);
  changeCell(1,0,'one,"two"');
  previewSourceTab.onclick();
  const editor = previewBody.children[0];
  assert.equal(editor.tag,'textarea');
  assert.equal(editor.value.replace(/\r/g,''),'A,B\n"one,""two""",2\n');
  editor.value = 'A,B\n3,2\n';
  editor.oninput();
  previewRenderedTab.onclick();
  changeCell(1,1,'4');
  await previewSave.onclick();
  await settle();
  assert.equal(posts.length,2);
  assert.equal(posts[1].replace,posts[0].sha256);
  assert.equal(posts[1].note,'');
  const read = async ({sha256,size}) => {
    await page.socket.onmessage({data:JSON.stringify({type:'read',request,id,sha256,start:0,length:size})});
    return Buffer.from(await sent.at(-1).arrayBuffer()).subarray(24).toString();
  };
  assert.equal(await read(posts[0]),'');
  assert.equal(await read(posts[1]),'\ufeffA,B\r\n3,4\r\n');
});

test('a browser node only publishes metadata, then serves requested slices and reports upload speed',async () => {
  const page = receiver(1);
  const sent = [], posts = [];
  page.socket.send = message => sent.push(message);
  const bytes = Buffer.alloc(2*1024*1024+15,0xac);
  bytes[17] = 123;
  const sha256 = Buffer.from(await webcrypto.subtle.digest('SHA-256',bytes)).toString('hex');
  const id = 'b'.repeat(24), request = 't'.repeat(24);
  page.fetch = async (url,options) => {
    if (url.endsWith('/files'))
      return {ok:true,json:async () => ({host:'pc',onDemand:true,uploads:true,files:page.files})};
    if (url.endsWith('/remove/'+id)) { page.files = []; return {ok:true}; }
    assert.equal(url,'/s/key/publish');
    assert.ok(options.body.length<512);
    const meta = JSON.parse(options.body);
    posts.push(meta);
    page.files = [{...meta,id,host:'pc',mine:true,onDemand:true}];
    return {status:201,text:async () => id};
  };
  await page.refresh();
  const blob = new File([bytes],'live.bin');
  assert.equal(await page.upload({files:[blob]}),true);
  await settle();
  assert.equal(posts.length,1);
  assert.equal(posts[0].sha256,sha256);
  assert.equal(posts[0].size,bytes.length);
  assert.equal(posts[0].note,'');
  assert.ok(sent.every(entry => typeof entry==='string'));
  assert.deepEqual(JSON.parse(sent.at(-1)),[id]);
  const read = extra => page.socket.onmessage({data:JSON.stringify({
    type:'read',request,id,sha256,start:15,length:1024,...extra
  })});
  await read({sha256:'wrong'});
  assert.equal(sent.at(-1).size,24);
  await read({length:524289});
  assert.equal(sent.at(-1).size,24);
  await read();
  const answer = Buffer.from(await sent.at(-1).arrayBuffer());
  assert.equal(answer.subarray(0,24).toString(),request);
  assert.deepEqual(answer.subarray(24),bytes.subarray(15,1039));
  page.now = 500;
  page.interval();
  assert.equal(page.elements.sendSpeed.textContent,'↑ 2.0 KiB/s');
  assert.equal(page.elements.totalDownloadSpeed.textContent,'');
  assert.equal(page.elements.sending.hidden,false);
  await page.unshare(page.files[0]);
  await settle();
  assert.equal(page.elements.sending.hidden,true);
  await read();
  assert.equal(sent.at(-1).size,24);
});

test('when a direct browser connection fails only the missing ranges are fetched and verified',async () => {
  const page = receiver(1);
  await settle();
  const data = Buffer.alloc(1048576+13,5);
  const sha256 = Buffer.from(await webcrypto.subtle.digest('SHA-256',data)).toString('hex');
  const live = {...file,onDemand:true,sha256,size:data.length};
  const ranges = [];
  let offered = 0, saved;
  page.RTCPeerConnection = class {
    constructor({iceServers}) { assert.equal(iceServers.length,0); ++offered; }
    createDataChannel() { throw Error('unsupported'); }
    close() {}
  };
  page.fetch = async (url,options) => {
    assert.equal(url,'/s/key/get/abc?v='+sha256);
    const [start,end] = options.headers.Range.slice(6).split('-').map(Number);
    ranges.push([start,end]);
    return new Response(data.subarray(start,end+1),{status:206,headers:{
      'Content-Length':String(end-start+1),'Content-Range':'bytes '+start+'-'+end+'/'+data.length
    }});
  };
  page.downloadFile = copy => { saved = copy; };
  await page.startDownload(live);
  assert.equal(offered,1);
  assert.deepEqual(ranges,[[0,1048575],[1048576,data.length-1]]);
  assert.deepEqual(Buffer.from(await saved.arrayBuffer()),data);
});

test('sliced upload reconciles a lost acknowledgement and does not replay the accepted prefix',async () => {
  const page = receiver(1);
  await settle();
  const size = 1024*1024, blob = new File([new Uint8Array(size+11)],'test.bin');
  const ranges = [], ids = [];
  let offset = 0;
  page.fetch = async (url,init) => {
    if (url.endsWith('/files')) return {ok:true,json:async()=>({files:[],uploads:true})};
    assert.equal(url,'/s/key/upload');
    ids.push(init.headers['X-Riwo-Item']);
    return {ok:true,json:async()=>({offset})};
  };
  page.XMLHttpRequest = class {
    headers = {};
    upload = {};
    open(method) { assert.equal(method,'POST'); }
    setRequestHeader(key,value) { this.headers[key]=value; }
    send(part) {
      ids.push(this.headers['X-Riwo-Item']);
      ranges.push(this.headers['Content-Range']);
      offset += part.size;
      if (ranges.length===1) this.onerror();
      else { this.status=201; this.responseText='done'; this.onload(); }
      this.onloadend();
    }
  };
  const upload = page.upload({files:[blob]});
  await settle();
  assert.equal(page.elements.percent.textContent,'等待重连…');
  assert.equal(page.elements.uploadSpeed.textContent,'');
  await page.tick(1000);
  assert.equal(await upload,true);
  assert.deepEqual(ranges,['bytes 0-1048575/1048587','bytes 1048576-1048586/1048587']);
  assert.equal(new Set(ids).size,1);
});

test('large desktop downloads verify the full digest without Web Crypto and never save mixed data',async () => {
  const page = receiver(1);
  await settle();
  const size = 33*1024*1024;
  const sha256 = Buffer.from(await webcrypto.subtle.digest('SHA-256',new Uint8Array(size))).toString('hex');
  page.crypto = {};
  let saves = 0, requests = 0;
  page.downloadFile = () => saves++;
  page.fetch = async (url,init) => {
    assert.equal(url,'/s/key/get/abc?v='+sha256);
    requests++;
    const [first,last] = init.headers.Range.substring(6).split('-').map(Number);
    const data = new Uint8Array(last-first+1);
    if (last===size-1) data[data.length-1]=42;
    return new Response(data,{status:206,headers:{'Content-Length':String(data.length),
      'Content-Range':'bytes '+first+'-'+last+'/'+size,'X-File-SHA256':sha256}});
  };
  await page.startDownload({...file,size,sha256});
  assert.equal(requests,33);
  assert.equal(saves,0);
  assert.match(page.elements.transfers.children[0].children[0].children[2].textContent,/校验失败/);
});

test('a changed final HEAD prevents saving even when every body byte was correct',async () => {
  const page = receiver(1);
  await settle();
  const bytes = new Uint8Array(4);
  const sha256 = Buffer.from(await webcrypto.subtle.digest('SHA-256',bytes)).toString('hex');
  let saved = false, checked = false;
  page.downloadFile = () => { saved=true; };
  const expected = page.readURL({...file,sha256,versioned:true});
  page.fetch = async (url,init) => {
    if (url.endsWith('/files')) return {ok:true,json:async()=>({files:[],uploads:true})};
    assert.equal(url,expected);
    if (init.method==='HEAD') {
      checked = true;
      return new Response(null,{status:200,headers:{'Content-Length':'4','X-File-SHA256':'b'.repeat(64)}});
    }
    return new Response(bytes,{status:206,headers:{'Content-Length':'4','Content-Range':'bytes 0-3/4','X-File-SHA256':sha256}});
  };
  await page.startDownload({...file,sha256,versioned:true});
  assert.ok(checked && !saved);
});

test('playing media releases the old source on replacement, and deletion stops the new one',async () => {
  const page = receiver(1);
  await settle();
  const first = {...file,name:'demo.mp4',videoType:'video/mp4',sha256:'a'.repeat(64)};
  const latest = {...first,sha256:'b'.repeat(64)};
  const create = page.document.createElement;
  page.document.createElement = tag => {
    const el = create(tag);
    if (tag==='video') Object.assign(el,{async play(){},pause(){this.paused=true;},
      removeAttribute(name){delete this[name];},load(){this.released=!this.src;}});
    return el;
  };
  page.updateFiles([first]);
  await page.showPreview(first);
  const {previewBody,previewError} = page.elements;
  const video = previewBody.children[0];
  assert.equal(video.src,'/s/key/get/abc?play=1&v='+first.sha256);
  page.updateFiles([latest]);
  assert.ok(video.paused && video.released);
  assert.match(previewError.textContent,/已更新/);
  assert.equal(previewBody.children[0].attributes['data-protection'],'notice');
  await previewBody.children[0].onclick();
  const second = previewBody.children[0];
  assert.equal(second.src,'/s/key/get/abc?play=1&v='+latest.sha256);
  page.updateFiles([],[{host:latest.host,id:latest.id,reason:'deleted'}]);
  assert.ok(second.paused && second.released);
  assert.match(previewError.textContent,/已删除/);
});

test('an open note holds a versioned reader until close, even after a reconnect',async () => {
  const page = receiver(1);
  await settle();
  const note = {...file,note:'text',versioned:true,sha256:'a'.repeat(64)};
  const node = new URL(page.readURL(note),'http://localhost').searchParams.get('node');
  assert.match(node,/^[0-9a-f]{32}$/);
  assert.notEqual(page.readURL(note),receiver(1).readURL(note),'each tab is a separate node');
  const views = [];
  let reads = 0;
  page.fetch = async (url,options) => {
    if (url.includes('/view?')) {
      const view = {url,options};
      views.push(view);
      return new Response(new ReadableStream({start(stream) {
        view.stream = stream;
        stream.enqueue(new Uint8Array([10]));
        options.signal.addEventListener('abort',() => stream.error(Error('closed')));
      }}));
    }
    ++reads;
    assert.equal(new URL(url,'http://localhost').searchParams.get('node'),node);
    return new Response('text',{headers:{'Content-Length':4,'X-File-SHA256':note.sha256}});
  };
  await page.showPreview(note);
  assert.equal(views.length,1);
  assert.equal(views[0].url,'/s/key/get/abc/view?v='+note.sha256+'&node='+node);
  assert.ok(!views[0].options.signal.aborted && page.elements.preview.open);
  views[0].stream.close();
  await settle();
  await page.tick(1000);
  assert.equal(views.length,2);
  assert.equal(views[1].url,views[0].url);
  assert.equal(reads,1);
  page.elements.previewClose.onclick();
  assert.ok(views[1].options.signal.aborted);
  await page.showPreview({...note,mine:true});
  assert.equal(views.length,2,'the publisher does not count its own preview');
  const url = 'http://192.168.1.6:9876/lan/source/get/abc';
  await page.showPreview({...note,url});
  assert.equal(views[2].url,url+'/view?v='+note.sha256+'&node='+node);
  assert.equal(views[2].options.credentials,'omit');
  assert.equal(views[2].options.referrerPolicy,'no-referrer');
  assert.equal(views[2].options.headers,undefined);
  page.events.pagehide();
  assert.ok(views[2].options.signal.aborted);
  await settle();
  assert.equal(page.timers.size,0);
});

test('publisher sees live reader counts in the list and preview, with IP details',async () => {
  const page = receiver(1);
  await settle();
  const own = {...file,mine:true,note:'text'};
  page.updateFiles([own]);
  page.elements.tabs.children[0].onclick();
  const btn = page.elements.files.children[0].children[0].children[1].children[0];
  assert.ok(btn.hidden);
  const msg = rows => page.socket.onmessage({data:JSON.stringify({type:'readers',id:own.id,rows})});
  msg([{ip:'192.168.0.22',mode:'play',client:'app',since:1000,connections:3}]);
  assert.ok(!btn.hidden);
  const glyph = btn.children[0];
  assert.equal(glyph.tag,'svg');
  assert.equal(btn.textContent,'1');
  assert.equal(btn.title,'1 个节点正在访问');
  assert.equal(btn.attributes['aria-label'],btn.title);
  btn.onclick();
  assert.equal(page.elements.readerTitle.textContent,btn.title);
  const info = page.elements.readerList.children[0];
  assert.equal(info.children[0].textContent,'192.168.0.22');
  assert.match(info.children[1].textContent,/播放.*3 个连接/);
  const sameIP = {ip:'192.168.0.22',client:'web',mode:'preview',since:1000,connections:1,ports:[5050]};
  const tab = {...sameIP,node:'a'.repeat(32)};
  msg([tab,{...sameIP,node:'b'.repeat(32)}]);
  assert.equal(btn.title,'2 个节点正在访问','different tabs can also share one HTTP/2 socket');
  assert.equal(page.elements.readerTitle.textContent,btn.title);
  assert.equal(page.elements.readerList.children[0].children[0].textContent,'192.168.0.22:5050');
  const direct = page.track({...tab,id:own.id,type:'offer',preview:true},{close() {}});
  direct.touch();
  assert.equal(btn.textContent,'2','a direct transfer and its preview stream share a node');
  assert.match(page.elements.readerList.children[0].textContent,/2 个连接/);
  direct.close();
  msg([]);
  assert.equal(page.elements.readerTitle.textContent,'当前没有节点访问');
  assert.ok(btn.hidden);
  msg([{...tab,ports:[5050,5051],connections:2}]);
  assert.equal(page.elements.readerList.children[0].children[0].textContent,'192.168.0.22:5050, 5051');
  page.elements.closeReaders.onclick();
  await page.showPreview(own);
  assert.ok(!page.elements.previewReaders.hidden);
  assert.equal(page.elements.previewReaders.children[0].tag,'svg');
  assert.equal(page.elements.previewReaders.textContent,'1');
  assert.equal(page.elements.previewReaders.title,btn.title);
  msg([]);
  assert.ok(btn.hidden && page.elements.previewReaders.hidden);
  msg([{ip:'192.168.0.22',connections:1},{ip:'192.168.0.23',connections:1}]);
  assert.ok(!btn.hidden && !page.elements.previewReaders.hidden);
  assert.equal(btn.children[0],glyph);
  assert.equal(btn.textContent,'2');
  assert.equal(page.elements.previewReaders.textContent,'2');
});

test('a slow file list cannot hide or resurrect live visitors on a web share',async () => {
  const page = receiver(1);
  await settle();
  const own = {...file,mine:true};
  const visitor = {ip:'192.168.0.22',client:'app',mode:'preview',since:1000,connections:1};
  const delayedRefresh = async (rows,older) => {
    let respond;
    page.fetch = () => new Promise(resolve => { respond = resolve; });
    const pending = page.refresh();
    page.socket.onmessage({data:JSON.stringify({type:'readers',id:own.id,rows})});
    respond({ok:true,json:async () => ({files:[own],uploads:true,readers:older})});
    await pending;
  };
  await delayedRefresh([visitor],{});
  page.elements.tabs.children[0].onclick();
  const count = () => page.elements.files.children[0].children[0].children[1].children[0];
  assert.equal(count().title,'1 个节点正在访问');
  page.elements.multiSelect.onclick();
  assert.equal(count().tag,'span');
  assert.ok(!count().hidden && !count().onclick);
  await delayedRefresh([],{[own.id]:[visitor]});
  assert.ok(count().hidden);
  page.elements.endSelection.onclick();
  assert.equal(count().tag,'button');
  assert.ok(count().hidden);
});

test('short desktop downloads remain briefly visible without blocking edits',async () => {
  const page = receiver(1);
  await settle();
  const own = {...file,mine:true,onDemand:true};
  page.updateFiles([own]);
  const command = {...own,type:'desktop',node:'c'.repeat(32),ip:'192.168.0.11',port:5088};
  const start = () => page.track(command,{close() {}});
  const rows = () => page.readersFor(own.id);
  start().close();
  assert.equal(rows().length,0,'an unused connection is not a visit');
  const transfer = start();
  transfer.touch();
  transfer.close();
  assert.equal(rows().length,1);
  assert.equal(rows()[0].connections,0);
  page.showReaders(own.id);
  assert.match(page.elements.readerList.textContent,/192\.168\.0\.11:5088.*桌面端.*下载.*刚刚访问/);
  const next = start();
  next.touch();
  assert.equal(rows().length,1);
  assert.equal(rows()[0].connections,1);
  await page.tick(1400);
  assert.equal(rows()[0].connections,1);
  next.close();
  await page.tick(1400);
  assert.equal(rows().length,0);
  const last = start();
  last.touch();
  last.close();
  page.stopServing(own.id);
  assert.equal(rows().length,0,'removing the share clears recent visits immediately');
});

test('download requests disjoint chunks, retries only a missing range and verifies assembled bytes',async () => {
  const page = receiver(1);
  await settle();
  const bytes = new Uint8Array(2*1024*1024+3);
  bytes[5]=1;
  bytes[1024*1024]=2;
  bytes[bytes.length-1]=3;
  const sha256 = Buffer.from(await webcrypto.subtle.digest('SHA-256',bytes)).toString('hex');
  const ranges = [];
  let saved, failure = true;
  page.downloadFile = copy => { saved=copy; };
  page.fetch = async (url,init) => {
    assert.equal(init.credentials,'omit');
    assert.equal(init.headers['X-Riwo-Client'],undefined);
    const range = init.headers.Range;
    ranges.push(range);
    const [first,last] = range.substring(6).split('-').map(Number);
    if (first===1048576 && failure) { failure=false; throw Error(); }
    return new Response(bytes.slice(first,last+1),{status:206,headers:{
      'Content-Length':String(last-first+1),'Content-Range':'bytes '+first+'-'+last+'/'+bytes.length
    }});
  };
  const download = page.startDownload({...file,size:bytes.length,sha256});
  await settle();
  assert.equal(ranges.length,3);
  await page.tick(1000);
  await download;
  assert.equal(ranges.length,4);
  assert.equal(ranges[3],'bytes=1048576-2097151');
  assert.deepEqual(new Uint8Array(await saved.arrayBuffer()),bytes);
});

test('live rates count streamed data before a range finishes and clear on pause and stall',async () => {
  const page = receiver(1);
  await settle();
  page.fetch = async (url,{signal}) => {
    const bytes = new Uint8Array(url.endsWith('/a') ? 1024 : 2048);
    const body = new ReadableStream({start(controller) {
      controller.enqueue(bytes);
      signal.addEventListener('abort',() => controller.error(Error()));
    }});
    return new Response(body,{status:206,headers:{
      'Content-Length':'4096','Content-Range':'bytes 0-4095/4096'
    }});
  };
  const pending = ['a','b'].map(id => page.startDownload({...file,id,size:4096}));
  await settle();
  const [a,b] = page.elements.transfers.children;
  const speed = row => row.children[0].children[3].textContent;
  const total = page.elements.totalDownloadSpeed;
  page.now = 500;
  page.interval();
  assert.equal(speed(a),'↓ 2.0 KiB/s');
  assert.equal(speed(b),'↓ 4.0 KiB/s');
  assert.equal(total.textContent,'↓ 6.0 KiB/s');
  a.children[1].onclick();
  await settle();
  assert.equal(speed(a),'');
  assert.equal(total.textContent,speed(b));
  page.now = 1000;
  page.interval();
  assert.equal(total.textContent,'↓ 0 B/s');
  b.children[1].onclick();
  await Promise.all(pending);
  assert.equal(total.textContent,'');
  assert.equal(page.interval,null);
});

test('invalid range cannot produce a saved file',async () => {
  const page = receiver(1);
  await settle();
  let saved = false;
  page.downloadFile = () => { saved=true; };
  page.fetch = async () => new Response('abcd',{status:200});
  await page.startDownload({...file,sha256:'a'.repeat(64)});
  assert.equal(saved,false);
  assert.match(page.elements.transfers.children[0].children[0].children[2].textContent,/分片范围/);
});

test('pause and continue keep completed browser chunks and skip them on resume',async () => {
  const page = receiver(1);
  await settle();
  const bytes = new Uint8Array(1024*1024+7);
  const sha256 = Buffer.from(await webcrypto.subtle.digest('SHA-256',bytes)).toString('hex');
  const requested = [];
  let saved;
  page.downloadFile = copy => { saved=copy; };
  page.fetch = async (url,{headers,signal}) => {
    requested.push(headers.Range);
    if (requested.length===2)
      return new Promise((_,reject) => signal.addEventListener('abort',() => reject(Error())));
    const [first,last] = headers.Range.slice(6).split('-').map(Number);
    return new Response(bytes.slice(first,last+1),{status:206,headers:{
      'Content-Length':String(last-first+1),'Content-Range':'bytes '+first+'-'+last+'/'+bytes.length
    }});
  };
  const download = page.startDownload({...file,size:bytes.length,sha256});
  await settle();
  const toggle = page.elements.transfers.children[0].children[1];
  toggle.onclick();
  await download;
  assert.equal(saved,undefined);
  assert.equal(toggle.textContent,'继续');
  await toggle.onclick();
  assert.deepEqual(requested,['bytes=0-1048575','bytes=1048576-1048582','bytes=1048576-1048582']);
  assert.equal(saved.size,bytes.length);
});

test('pausing a browser upload waits for explicit resume and queries the committed offset',async () => {
  const page = receiver(1);
  await settle();
  let statusChecks=0, sends=0;
  page.fetch = async url => {
    if (url.endsWith('/files')) return {ok:true,json:async()=>({files:[],uploads:true})};
    ++statusChecks;
    return {ok:true,json:async()=>({offset:sends===0 ? 0 : 1048576})};
  };
  page.XMLHttpRequest = class {
    upload = {};
    open() {}
    setRequestHeader() {}
    abort() { this.onabort(); this.onloadend(); }
    send(part) {
      if (++sends===1) return;
      assert.equal(part.size,1);
      this.status=201;
      this.responseText='ok';
      this.onload();
      this.onloadend();
    }
  };
  const pending = page.upload({files:[new File([new Uint8Array(1048577)],'upload.bin')]});
  await settle();
  page.elements.pauseUpload.onclick();
  await settle();
  assert.equal(sends,1);
  assert.equal(page.elements.pauseUpload.textContent,'继续');
  page.elements.pauseUpload.onclick();
  assert.equal(await pending,true);
  assert.equal(statusChecks,2);
});

test('download all enqueues every page once and follows the live FIFO file limit',async () => {
  const page = receiver(1);
  await settle();
  const entries = Array.from({length:51},(_,i) => ({...file,id:String(i),sha256:'a'.repeat(64)}));
  entries.push({...entries[0],mine:true,id:'local'});
  let limit = 2;
  const starts = [], active = new Set();
  page.fetch = async (url,options) => {
    if (url.endsWith('/files')) return {ok:true,json:async()=>({files:entries,maxTransfers:limit})};
    const id = url.split('?')[0].split('/').at(-1);
    starts.push(id);
    active.add(id);
    return new Promise((_,reject) => {
      options.signal.addEventListener('abort',() => { active.delete(id); reject(Error()); });
    });
  };
  await page.refresh();
  const {transfers,downloadAll,transferCount} = page.elements;
  downloadAll.onclick();
  downloadAll.onclick();
  await settle();
  assert.equal(transfers.children.length,51);
  assert.equal(downloadAll.disabled,true);
  assert.deepEqual(starts,['0','1']);
  assert.equal(transferCount.textContent,'传输中 2 / 2');
  assert.equal(transfers.children[2].children[0].children[2].textContent,'排队中 · 1');
  const toggle = i => transfers.children[i].children[1].onclick();
  toggle(0);
  await settle();
  assert.deepEqual([...active],['1','2']);
  toggle(0);
  assert.equal(starts.length,3);
  transfers.children[1].children[2].onclick();
  await settle();
  assert.deepEqual([...active],['2','0']);
  limit = 1;
  await page.refresh();
  await settle();
  assert.deepEqual([...active],['0']);
  limit = 3;
  await page.refresh();
  await settle();
  assert.deepEqual([...active],['0','2','3']);
  limit = 12;
  await page.refresh();
  await settle();
  assert.equal(active.size,12);
  assert.equal(transferCount.textContent,'传输中 12 / 12');
  limit = 0;
  await page.refresh();
  await settle();
  assert.equal(active.size,12);
});

test('a disconnected browser file yields its slot while it waits to retry',async () => {
  const page = receiver(1);
  await settle();
  const entries = ['a','b'].map(id=>({...file,id,sha256:id.repeat(64)}));
  const started = [];
  page.fetch = async (url,options) => {
    if (url.endsWith('/files')) return {ok:true,json:async()=>({files:entries,maxTransfers:1})};
    started.push(url.split('?')[0].split('/').at(-1));
    if (started.length===1) throw Error();
    return new Promise((_,reject)=>options.signal.addEventListener('abort',()=>reject(Error())));
  };
  await page.refresh();
  page.elements.downloadAll.onclick();
  await settle();
  assert.deepEqual(started,['a','b']);
  await page.tick(1000);
  assert.deepEqual(started,['a','b']);
  page.elements.transfers.children[1].children[1].onclick();
  await settle();
  assert.deepEqual(started,['a','b','a']);
});

test('file selections span pages and refreshes but reset when switching lists',async () => {
  const page = receiver(1);
  await settle();
  const entries = Array.from({length:54},(_,i) => ({...file,id:String(i),sha256:'a'.repeat(64)}));
  const local = {...entries[0],mine:true,id:'local'};
  page.updateFiles([...entries,local]);
  const e = page.elements;
  const pick = (i,keys = {}) => e.files.children[i].onclick(keys);
  pick(1,{ctrlKey:true});
  assert.equal(e.transferCount.textContent,'已选 1');
  assert.equal(e.files.children[1].attributes['aria-checked'],'true');
  pick(3,{shiftKey:true});
  assert.equal(e.transferCount.textContent,'已选 3');
  pick(0,{ctrlKey:true});
  e.pager.children[3].onclick();
  pick(1,{ctrlKey:true,shiftKey:true});
  assert.equal(e.transferCount.textContent,'已选 52');
  e.selectAll.onclick();
  assert.equal(e.transferCount.textContent,'已选 54');
  e.selectAll.onclick();
  assert.equal(e.downloadAll.disabled,true);
  e.endSelection.onclick();
  e.multiSelect.onclick();
  pick(2);
  pick(3);
  page.updateFiles([...entries.slice(0,53).reverse(),local]);
  assert.equal(e.transferCount.textContent,'已选 1');
  e.pager.children[1].onclick();
  assert.equal(e.files.children[0].attributes['aria-checked'],'true');
  e.pager.children[3].onclick();
  e.tabs.children[0].onclick();
  assert.equal(e.multiSelect.hidden,false);
  assert.equal(e.downloadGroup.hidden,true);
  e.multiSelect.onclick();
  e.selectAll.onclick();
  const removed = [];
  page.fetch = async (url,init) => {
    if (init.method==='POST') removed.push(url);
    return {ok:true,json:async()=>({files:entries.slice(0,53)})};
  };
  await e.unshareSelected.onclick();
  assert.deepEqual(removed,['/s/key/remove/local']);
  e.tabs.children[1].onclick();
  assert.equal(e.multiSelect.hidden,false);
  assert.equal(e.selectAll.hidden,true);
  e.multiSelect.onclick();
  assert.equal(e.transferCount.textContent,'已选 0');
  pick(2);
  assert.equal(e.transferCount.textContent,'已选 1');
  const started = [];
  page.fetch = async url => { started.push(url); return new Promise(()=>{}); };
  e.downloadAll.onclick();
  await settle();
  assert.deepEqual(started,['/s/key/get/52?v='+entries[52].sha256]);
  assert.equal(e.downloadTo.textContent,'全部下载至');
});

test('task multiselect pauses, resumes and cancels a range without stopping unrelated jobs',async () => {
  const page = receiver(1);
  await settle();
  const entries = Array.from({length:4},(_,i) => ({...file,id:String(i),sha256:'a'.repeat(64)}));
  page.updateFiles(entries);
  const active = new Set();
  page.fetch = async (url,{signal}) => {
    const id = url.split('?')[0].split('/').at(-1);
    active.add(id);
    return new Promise((_,reject) => signal.addEventListener('abort',() => { active.delete(id); reject(Error()); }));
  };
  const e = page.elements;
  e.downloadAll.onclick();
  await settle();
  const jobs = e.transfers.children;
  e.multiSelect.onclick();
  e.selectAll.onclick();
  jobs[1].onclick({ctrlKey:true});
  assert.equal(e.multiSelect.hidden,false);
  e.multiSelect.onclick();
  assert.equal(e.multiTasks.hidden,false);
  assert.equal(e.transferCount.textContent,'已选 0');
  jobs[1].onclick({ctrlKey:true});
  jobs[3].onclick({shiftKey:true});
  assert.equal(e.taskCount.textContent,'已选 3');
  assert.equal(jobs[1].attributes['aria-checked'],'true');
  assert.equal(jobs[0].attributes['aria-checked'],'false');
  const space = {target:jobs[0],key:' ',preventDefault() {}};
  jobs[0].onkeydown(space);
  assert.equal(jobs[0].attributes['aria-checked'],'true');
  jobs[0].onkeydown(space);
  e.pauseTasks.onclick();
  await settle();
  assert.deepEqual([...active],['0']);
  e.resumeTasks.onclick();
  await settle();
  assert.deepEqual([...active],['0','1','2']);
  e.cancelTasks.onclick();
  await settle();
  assert.deepEqual([...active],['0']);
  assert.deepEqual(jobs.map(j=>!!j.removed),[false,true,true,true]);
  e.multiTasks.onclick();
  e.selectTasks.onclick();
  assert.equal(e.taskCount.textContent,'已选 1');
  e.cancelTasks.onclick();
  await settle();
  assert.equal(e.taskBar.hidden,true);
});

test('download to a folder handles cancellation, unavailable APIs, and duplicate names',async () => {
  const page = receiver(1);
  await settle();
  const bytes = Buffer.from('copy');
  const sha256 = Buffer.from(await webcrypto.subtle.digest('SHA-256',bytes)).toString('hex');
  const entries = ['a','b','c'].map(id=>({...file,id,name:'photo.txt',sha256}));
  page.updateFiles(entries);
  const e = page.elements;
  await e.downloadTo.onclick();
  assert.match(e.notice.textContent,/不支持选择文件夹/);
  page.showDirectoryPicker = async () => { throw Object.assign(Error(),{name:'AbortError'}); };
  await e.downloadTo.onclick();
  assert.equal(e.transfers.children.length,0);
  e.multiSelect.onclick();
  e.files.children[1].onclick({});
  e.files.children[2].onclick({});
  assert.equal(e.downloadTo.textContent,'下载至');
  const saved = new Map([['photo.txt','original']]);
  page.showDirectoryPicker = async options => {
    assert.equal(options.mode,'readwrite');
    return {name:'target',async getFileHandle(name,{create}={}) {
      if (!saved.has(name)) {
        if (!create) throw Object.assign(Error(),{name:'NotFoundError'});
        saved.set(name,'');
      }
      return {name,async createWritable() {
        return {async write(blob) { saved.set(name,await blob.text()); },async close() {}};
      }};
    }};
  };
  const requests = [];
  page.fetch = async url => {
    requests.push(url);
    return new Response(bytes,{status:206,headers:{'Content-Length':'4','Content-Range':'bytes 0-3/4'}});
  };
  await e.downloadTo.onclick();
  for (let i=0;i<100 && !e.nameConflict.open;++i) await settle();
  assert.ok(e.nameConflict.open);
  assert.equal(e.conflictPath.textContent,'target/photo.txt');
  assert.equal(e.applyConflict.hidden,false);
  assert.equal(e.applyToBatch.checked,false);
  e.applyToBatch.checked = true;
  e.numberConflict.onclick();
  for (let i=0;i<100 && !saved.get('photo (2).txt');++i) await settle();
  assert.deepEqual(requests,['/s/key/get/b?v='+sha256,'/s/key/get/c?v='+sha256]);
  assert.deepEqual([...saved],[['photo.txt','original'],['photo (1).txt','copy'],['photo (2).txt','copy']]);
  assert.equal(e.downloadAll.disabled,false);
  page.showDirectoryPicker = async () => ({getFileHandle:async()=>{ throw Error('permission'); }});
  await e.downloadTo.onclick();
  const row = e.transfers.children[2].children;
  for (let i=0;i<100 && row[1].textContent!=='保存';++i) await settle();
  assert.match(row[0].children[2].textContent,/手动下载/);
  let manual;
  page.downloadFile = copy => { manual = copy; };
  row[1].onclick();
  assert.equal(await manual.text(),'copy');
});

test('folder conflicts remember only the current batch and never overwrite a directory',async () => {
  const page = receiver(1);
  await settle();
  const e = page.elements;
  const files = new Map([['a.txt','old'],['b.txt','old']]);
  const folder = {name:'dest',async getFileHandle(name,{create}={}) {
    if (name==='dir') throw Object.assign(Error(),{name:'TypeMismatchError'});
    if (!files.has(name) && !create) throw Object.assign(Error(),{name:'NotFoundError'});
    return {name,async createWritable() {
      return {async write(data) { files.set(name,await data.text()); },async close() {}};
    }};
  }};
  const save = (name,batch) => page.saveInFolder(folder,new File(['new'],name),batch);
  const overwrite = {};
  const a = save('a.txt',overwrite), b = save('b.txt',overwrite);
  await settle();
  assert.equal(e.nameConflict.open,true);
  assert.equal(files.get('a.txt'),'old');
  e.applyToBatch.checked = true;
  e.overwriteConflict.onclick();
  assert.deepEqual(await Promise.all([a,b]),['a.txt','b.txt']);
  assert.deepEqual([...files.values()],['new','new']);
  const directory = save('dir',overwrite);
  await settle();
  assert.ok(e.overwriteConflict.disabled);
  e.numberConflict.onclick();
  assert.equal(await directory,'dir (1)');
  const skip = {};
  const first = save('a.txt',skip);
  await settle();
  assert.equal(e.applyToBatch.checked,false);
  e.applyToBatch.checked = true;
  e.cancelConflict.onclick();
  assert.equal(await first,null);
  assert.equal(await save('b.txt',skip),null);
  assert.equal(await save('fresh.txt',skip),'fresh.txt');
  const single = save('a.txt');
  await settle();
  assert.ok(e.nameConflict.open && e.applyConflict.hidden);
  e.nameConflict.close();
  assert.equal(await single,null);
});

test('upload error selection handles new errors and keyboard shortcuts independently',async () => {
  let copied;
  const page = receiver(1,{clipboard:{async writeText(text) { copied = text; }}});
  await settle();
  const e = page.elements;
  page.reportError('a');
  page.reportError('b');
  e.multiErrors.onclick();
  e.results.children[0].onclick({});
  page.reportError('c');
  assert.equal(e.errorCount.textContent,'已选 1');
  await e.copyErrors.onclick();
  assert.equal(copied,'b');
  page.events.keydown({ctrlKey:true,key:'a',preventDefault() {}});
  assert.equal(e.errorCount.textContent,'已选 3');
  page.events.keydown({key:'Escape'});
  assert.equal(e.multiErrors.hidden,false);
  e.results.children[0].onclick({ctrlKey:true});
  e.results.children[1].onclick({shiftKey:true});
  await e.copyErrors.onclick();
  assert.equal(copied,'c\nb');
  e.dismissErrors.onclick();
  assert.deepEqual(e.results.children.map(row=>!!row.removed),[true,true,false]);
});

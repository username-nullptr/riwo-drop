import assert from 'node:assert/strict';
import { test } from 'node:test';
import { file, receiver, servePreview, settle } from './fixture.mjs';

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
  const {decode} = await import('../../vendor/tiff.min.mjs');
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

import assert from 'node:assert/strict';
import { test } from 'node:test';
import { file, receiver, settle } from './fixture.mjs';

test('encrypted pages drop plaintext shares before preview, playback or download',async () => {
  const page = receiver(1,{}, {},'https:');
  const plain = {...file,url:'http://192.168.1.2:5000/lan/x/get/abc'};
  const secure = {...file,url:'https://192.168.1.3:5000/lan/y/get/abc'};
  page.files = [plain,secure];
  await page.refresh();
  assert.equal(page.elements.files.children.length,1);
  assert.equal(page.elements.files.children[0].children[2].href,secure.url);
  for (const mode of ['','view','play','preview'])
    assert.throws(() => page.readURL(plain,mode),/未加密/);
});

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

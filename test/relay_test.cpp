#include "share/readertracker.h"
#include "share/webshares.h"
#include "share/relay.h"
#include <riwo/websocket/client.h>
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QFile>
#include <QImage>
#include <QTemporaryDir>
#include <algorithm>
#include <condition_variable>
#include <iostream>
#include <future>

using namespace std::chrono_literals;
namespace http = riwo::http;
namespace ws = riwo::websocket;

void check(bool result, const char* what)
{
    if (!result) throw std::runtime_error(what);
}

QByteArray body(const http::reply& reply)
{
    auto bytes = reply.buffered_body();
    return QByteArray(reinterpret_cast<const char*>(bytes.data()), bytes.size());
}

void readerLifetimes()
{
    drop::ReaderTracker tracker;
    const auto now = std::chrono::steady_clock::now();
    int requests[3];
    const drop::ReaderTracker::Reader node{"127.0.0.1","preview","web","tab",8080};
    tracker.begin(&requests[0],"file",node);
    tracker.begin(&requests[1],"file",node);
    tracker.begin(&requests[2],"other",node);
    auto row = tracker.snapshot(now).rows["file"].first().toObject();
    check(row["connections"]==2 && row["ports"].toArray().size()==1,"one port for parallel streams");
    tracker.end(&requests[0],now);
    check(!tracker.snapshot(now).cooling,"one stream is still active");
    tracker.end(&requests[1],now);
    check(tracker.snapshot(now+1399ms).cooling && !tracker.snapshot(now+1400ms).rows.contains("file"),
          "the last stream expires after the grace period");
    tracker.invalidate("other");
    check(!tracker.end(&requests[2],now) && tracker.snapshot(now).rows.isEmpty(),"late callbacks cannot revive a reader");
}

void browserLifetimes()
{
    drop::WebShares<int> web;
    const auto now = std::chrono::steady_clock::now();
    web.publish("live","owner",true,now);
    web.publish("stored","owner",false,now);
    web.connect(1);
    web.bind(1,"other");
    check(web.offer(1,{"live"}).empty(),"another owner cannot serve a file");
    check(web.expired(now+2s)==QStringList{"live"},"polling uploads have a longer grace period");
    web.connect(2);
    web.bind(2,"owner");
    web.offer(2,{"live"});
    check(web.provider("live")==2 && web.expired(now+30s).empty(),"an owner tab keeps both shares alive");
    web.disconnect(2,now);
    check(web.expired(now+1999ms).empty() && web.expired(now+2s).size()==2,"reload grace applies to both shares");
}

int main(int argc, char** argv)
try {
    QCoreApplication app(argc, argv);
    readerLifetimes();
    browserLifetimes();
    QTemporaryDir dir;
    QFile source(dir.filePath("演示 + #.bin"));
    QByteArray bytes(512003, '\x81');
    // A text prefix alone must not enable preview for the binary payload.
    std::fill_n(bytes.begin(),150000,'A');
    bytes[150000] = '\0';
    auto sha = QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex();
    check(source.open(QIODevice::WriteOnly) && source.write(bytes) == bytes.size(), "fixture");
    source.close();

    std::mutex mutex;
    std::condition_variable changed;
    drop::State last;
    int preparations = 0;
    drop::Relay relay([&](const auto& state, QString message, bool error) {
        std::lock_guard lock(mutex);
        if (state.preparing>last.preparing) ++preparations;
        if (!message.isEmpty()) std::cerr << (error ? "error: " : "") << message.toStdString() << '\n';
        last = state;
        changed.notify_all();
    });
    auto wait = [&](auto condition) {
        std::unique_lock lock(mutex);
        check(changed.wait_for(lock, 5s, [&] { return condition(last); }), "state timeout");
        return last;
    };
    relay.listen("127.0.0.1", 60s);
    const auto session = wait([](auto& s) { return !s.link.isEmpty(); });
    auto base = session.link.toStdString();
    const auto barrier = [&](quint64 command) {
        relay.rebind(session.discoveryId,{session.address,session.adapterId,{session.address}},command);
        wait([&](auto& s){ return s.shareCommand==command; });
    };
    riwo::io_context_t io;
    http::client_config config;
    config.proxy.use_environment = false;
    http::client client(io, config);
    auto get = [&](std::string path) {
        return client.fetch(http::request(http::method::get, base + path));
    };
    const auto receiver = body(get(""));
    check(receiver.contains("function showPreview(") && receiver.contains("function previewPdf(") &&
          receiver.contains("function startDownload(") && receiver.contains("function upload(") &&
          receiver.contains("function selection(") && !receiver.contains("/*browser-"),
          "the served page includes all receiver scripts");
    check(receiver.contains("Riwo Drop") && receiver.contains("function structuredPreview"), "receiver resource");
    for (const auto name : {"pdf.min.mjs","pdf.worker.min.mjs","tiff.min.mjs"}) {
        const auto module = get(std::string("/preview/")+name);
        check(module.status().code()==200 && module.headers().find_first("Content-Type")=="text/javascript; charset=utf-8" &&
              body(module).size()>10000,"offline preview decoder");
    }
    check(get("/preview/unknown.mjs").status().code()==404 && get("wrong/preview/pdf.min.mjs").status().code()==404,
          "preview modules require a valid session and a known name");
    check(get("wrong/files").status().code() == 404, "invalid key");
    ws::client_config liveConfig;
    liveConfig.http = config;
    ws::client watcher(io, liveConfig);
    auto live = watcher.open(riwo::url("ws" + base.substr(4) + "/live"));
    wait([](auto& s) { return s.clients == 1; });
    for (int i=0;i<20;++i) relay.share(source.fileName());
    auto item = wait([](auto& s) { return s.items.size() == 1; }).items.first();
    relay.share(dir.filePath("./演示 + #.bin"));
    barrier(1);
    {
        std::lock_guard lock(mutex);
        check(preparations==1,"one disk scan for repeated pending and published paths");
    }
    check(item.path==source.fileName(),"the original binary is shared directly");
    check(live.read<std::string>().body == "refresh", "WebSocket notification");
    check(item.sha.toLatin1() == sha && body(get("/files")).contains(sha), "hash");
    check(!item.textFile && !item.imageFile && body(get("/files")).contains("\"imageFile\":false"),
          "binary shares disable preview");
    std::string path = "/get/" + item.id.toStdString();
    auto file = get(path);
    check(file.status().code() == 200 && body(file) == bytes, "binary download");
    check(get(path+"?v="+item.sha.toStdString()).status().code()==200,"version accepted");
    const auto activity = wait([&](auto& s) { return !s.readers.value(item.id).isEmpty(); }).readers.value(item.id);
    check(activity.size()==1 && activity.first().toObject()["ip"]=="127.0.0.1" &&
          !body(get("/files")).contains("connections"),"deduplicated reader details stay private");
    auto cd = file.headers().find_first("Content-Disposition");
    check(cd && cd->starts_with("attachment; filename=\"download.bin\"; filename*=UTF-8''") &&
          cd->find("%20%2B%20%23.bin") != std::string_view::npos, "mobile and UTF-8 filenames");
    auto head = client.fetch(http::request(http::method::head, base + path));
    check(head.status().code() == 200 && body(head).isEmpty() &&
          head.headers().find_first("Content-Disposition") == cd &&
          head.headers().find_first("Content-Length") == std::to_string(bytes.size()), "download metadata");
    http::request firstRange(http::method::get, base + path);
    firstRange.headers().add("Range", "bytes=0-");
    auto initial = client.fetch(std::move(firstRange));
    check(initial.status().code() == 206 && body(initial) == bytes, "download manager initial range");
    http::request range(http::method::get, base + path);
    range.headers().add("Range", "bytes=1-4096");
    auto part = client.fetch(std::move(range));
    check(part.status().code() == 206 && body(part) == bytes.mid(1, 4096), "range");
    http::request conditional(http::method::get, base + path);
    conditional.headers().add("If-None-Match", *file.headers().find_first("ETag"));
    check(client.fetch(std::move(conditional)).status().code() == 304, "ETag");
    check(body(get("/files")).contains("\"maxTransfers\":3"),"default browser concurrency");
    relay.setMaxTransfers(drop::maxTransferLimit());
    check(live.read<std::string>().body=="refresh" &&
          body(get("/files")).contains("\"maxTransfers\":"+QByteArray::number(drop::maxTransferLimit())),
          "publish this machine's maximum to browsers");
    relay.setMaxTransfers(2);
    check(live.read<std::string>().body=="refresh" && body(get("/files")).contains("\"maxTransfers\":2"),
          "open web clients receive new capacity");
    auto upload = [&](bool foreign) {
        http::request request(http::method::post, base + "/upload?name=..%2Ftest.bin");
        request.headers().add("X-Riwo-Client",std::string(32,'a'));
        if (foreign) request.headers().add("Origin", "http://other.invalid");
        request.set_body(riwo::buffer(bytes.constData(), bytes.size()));
        return client.fetch(std::move(request));
    };
    check(upload(false).status().code() == 403, "upload defaults off");
    relay.allowUploads(true);
    wait([](auto& s) { return s.uploads; });
    check(live.read<std::string>().body == "refresh" && body(get("/files")).contains("\"uploads\":true"),
          "enable uploads on an open receiver page");
    check(upload(true).status().code() == 403, "origin");
    auto received = upload(false);
    check(received.status().code() == 201, "upload");
    auto web = wait([](auto& s) { return s.items.size() == 2; }).items.first();
    check(!web.source.isEmpty() && !web.name.contains('/') && body(received)==web.id.toLatin1(),"web share");
    check(!web.textFile && !web.imageFile,"browser binary with a long text prefix");
    auto asClient = [&](char owner, bool remove) {
        http::request request(remove ? http::method::post : http::method::get,
            base+(remove ? "/remove/"+web.id.toStdString() : "/files"));
        request.headers().add("X-Riwo-Client",std::string(32,owner));
        return client.fetch(std::move(request));
    };
    check(body(asClient('a',false)).contains("\"mine\":true") &&
          !body(asClient('b',false)).contains("\"mine\":true"),"browser identity");
    check(asClient('b',true).status().code()==404 &&
          body(get("/get/"+web.id.toStdString()))==bytes,"only owner can revoke");
    wait([&](auto& s) { return !s.readers.value(web.id).isEmpty(); });
    check(body(asClient('a',false)).contains("connections") &&
          !body(asClient('b',false)).contains("connections") && !body(get("/files")).contains("connections"),
          "only the browser publisher sees reader information");
    check(live.read<std::string>().body=="refresh","web share is public");
    relay.allowUploads(false);
    wait([](auto& s) { return !s.uploads; });
    check(live.read<std::string>().body=="refresh" && upload(false).status().code()==403,"disable uploads");
    check(asClient('a',true).status().code()==200,"owner can revoke even with uploads disabled");
    wait([](auto& s) { return s.items.size()==1; });
    check(get("/get/"+web.id.toStdString()).status().code()==404,"revoked web share");
    relay.note("保留");
    wait([](auto& s) { return s.items.size()==2; });
    relay.remove(item.id);
    wait([](auto& s) { return s.items.size() == 1; });
    check(get(path).status().code() == 404, "revoked");
    // The original URL cannot cross a version boundary.
    QFile csv(dir.filePath("report.csv"));
    const auto v1 = QByteArray::fromHex("efbbbf")+"a,b\r\n1,2\r\n";
    check(csv.open(QIODevice::WriteOnly) && csv.write(v1)==v1.size(),"local CSV");
    csv.close();
    relay.share(csv.fileName());
    const auto report = wait([](auto& s) { return s.items.size()==2; }).items.first();
    const auto bare = "/get/"+report.id.toStdString();
    auto url = bare+"?v="+report.sha.toStdString();
    auto rangeRead = [&](const std::string& range) {
        http::request request(http::method::get,base+url);
        request.headers().add("Range",range);
        return body(client.fetch(std::move(request)));
    };
    check(report.textFile && rangeRead("bytes=0-4")==v1.left(5) &&
          body(get("/files")).contains("versioned"),"versioned read advertised");
    auto save = [&](drop::FileEdit edit) {
        std::promise<drop::EditResult> promise;
        relay.saveEdit(edit,[&](auto result) { promise.set_value(result); });
        return promise.get_future().get();
    };
    auto result = save({report.id,report.sha,"a,b\n3,4\n"});
    const auto v2 = QByteArray::fromHex("efbbbf")+"a,b\r\n3,4\r\n";
    check(get(url).status().code()==412 && get(bare).status().code()==412 &&
          client.fetch(http::request(http::method::head,base+url)).status().code()==412,"reject stale URL and HEAD");
    url = bare+"?v="+result.sha.toStdString();
    check(result.status=="saved" && body(get(url))==v2 && rangeRead("bytes=5-")==v2.mid(5),
          "ranges follow the new CSV and preserve BOM and newlines");
    check(csv.open(QIODevice::ReadOnly) && csv.readAll()==v2,"CSV source updated");
    csv.close();
    const auto disk = QByteArray::fromHex("fffe61000d000a00");
    check(csv.open(QIODevice::WriteOnly) && csv.write(disk)==disk.size(),"external edit");
    csv.close();
    const auto external = wait([&](auto& s) { return s.items.first().sha!=result.sha; }).items.first();
    check(get(url).status().code()==412,"external edit invalidates the old version");
    url = bare+"?v="+external.sha.toStdString();
    drop::FileEdit draft{report.id,result.sha,"draft",{}, {},false,false,"a,b\r\n3,4\r\n",v2.left(4)};
    auto collision = save(draft);
    check(collision.status=="conflict" && body(get(url))==disk,"external changes prompt without retaining stale content");
    draft.destination = dir.filePath("draft.csv");
    QFile exported(draft.destination);
    check(save(draft).status=="exported" && exported.open(QIODevice::ReadOnly) &&
          exported.readAll()==QByteArray::fromHex("efbbbf")+"draft","save edited draft separately");
    draft.destination.clear();
    draft.expected = collision.sha;
    const auto newer = QByteArray::fromHex("fffe63000d000a00");
    check(csv.open(QIODevice::WriteOnly) && csv.write(newer)==newer.size(),"edit while dialog is open");
    csv.close();
    const auto second = save(draft);
    check(second.status=="conflict" && second.sha!=collision.sha && csv.open(QIODevice::ReadOnly) &&
          csv.readAll()==newer,"a stale force-save cannot overwrite a second edit");
    csv.close();
    draft.expected = second.sha;
    draft.reload = true;
    auto reloaded = save(draft);
    url = bare+"?v="+reloaded.sha.toStdString();
    check(reloaded.status=="reloaded" && body(get(url))==newer,"reload from disk explicitly");
    const auto encoded = save({report.id,reloaded.sha,"b\n"});
    url = bare+"?v="+encoded.sha.toStdString();
    check(encoded.status=="saved" &&
          body(get(url))==QByteArray::fromHex("fffe62000d000a00"),"preserve UTF-16LE");
    relay.remove(report.id);
    wait([](auto& s) { return s.items.size()==1; });
    check(get(url).status().code()==404,"unshare edited file");

    QFile large(dir.filePath("large.log"));
    const auto big = QByteArray(16*1024*1024,'a')+"old";
    check(large.open(QIODevice::WriteOnly) && large.write(big)==big.size(),"large text source");
    large.close();
    relay.share(large.fileName());
    const auto log = wait([](auto& s){return s.items.size()==2;}).items.first();
    auto directURL = "/get/"+log.id.toStdString()+"?v="+log.sha.toStdString();
    auto tail = [&] {
        http::request request(http::method::get,base+directURL);
        request.headers().add("Range","bytes=-3");
        return body(client.fetch(std::move(request)));
    };
    check(log.textFile && tail()=="old","read large text range");
    auto next = save({log.id,log.sha,"new"});
    directURL = "/get/"+log.id.toStdString()+"?v="+next.sha.toStdString();
    check(next.status=="saved" && tail()=="new","read updated content after saving large text");
    check(large.remove(),"remove shared text");
    wait([](auto& s){return s.items.first().missing;});
    check(get(directURL).status().code()==410,"deleted file has no cached copy");
    drop::FileEdit restore{log.id,next.sha,"restored",{}, {},false,false,"new","new"};
    const auto deleted = save(restore);
    check(deleted.status=="conflict" && deleted.sha=="missing","deleted source prompts before saving");
    restore.expected = deleted.sha;
    const auto restored = save(restore);
    directURL = "/get/"+log.id.toStdString()+"?v="+restored.sha.toStdString();
    check(restored.status=="saved" && body(get(directURL))=="restored","force save recreates deleted source");
    check(large.remove(),"delete restored source");
    wait([](auto& s){return s.items.first().missing;});
    check(large.open(QIODevice::WriteOnly) && large.write("private")==7,"reuse original name");
    large.close();
    auto pendingReview = wait([](auto& s){ return s.items.first().review; }).items.first();
    const auto replacement = "/get/"+log.id.toStdString()+"?v="+pendingReview.sha.toStdString();
    check(get(replacement).status().code()==410 && !body(get("/files")).contains("large.log"),
          "same-path replacement stays private");
    relay.approve(log.id,pendingReview.sha);
    wait([](auto& s){ return !s.items.first().review; });
    check(body(get(replacement))=="private","explicitly publish replacement");
    relay.remove(log.id);
    wait([](auto& s){return s.items.size()==1;});

    QImage picture(32,16,QImage::Format_RGB32);
    picture.fill(Qt::blue);
    relay.imageNote(picture,"截图");
    const auto imageNote = wait([](auto& s) { return s.items.size()==2; }).items.first();
    const auto manifest = body(get("/files"));
    check(imageNote.imageNote && imageNote.imageFile && imageNote.note.isEmpty() &&
          manifest.contains("\"imageNote\":true") && manifest.contains(imageNote.name.toUtf8()) &&
          !manifest.contains(imageNote.path.toUtf8()),"screenshot has public image metadata and a private path");
    const auto png = body(get("/get/"+imageNote.id.toStdString()+"?v="+imageNote.sha.toStdString()));
    check(QImage::fromData(png,"PNG")==picture,"image note serves the original pixels");
    relay.remove(imageNote.id);
    wait([](auto& s){return s.items.size()==1;});
    check(QFile::remove(imageNote.path),"remove test image");

    relay.note("中文便签");
    auto note = wait([](auto& s) { return s.items.size() == 2; }).items.first();
    check(body(get("/get/" + note.id.toStdString())) == "中文便签", "UTF-8 note");
    const auto prefix = QString(drop::noteLimit-1,'a');
    const auto longNote = prefix + QStringLiteral("🌿结尾");
    relay.note(longNote);
    auto snippet = wait([](auto& s) { return s.items.size()==3; }).items.first();
    check(snippet.textFile && snippet.note==prefix && !snippet.completeNote() && !body(get("/files")).contains("结尾"),
          "manifest excerpt omits partial UTF-8 and the rest of the note");
    check(body(get("/get/"+snippet.id.toStdString()))==longNote.toUtf8(),"complete note still served");
    const auto edit = QStringLiteral("新内容\n第二行");
    relay.saveNote(snippet.id,snippet.sha,edit,{},[](bool){});
    auto updated = wait([&](auto& s) { return s.items.first().note==edit; }).items.first();
    check(updated.id==snippet.id && updated.sha!=snippet.sha &&
          body(get("/get/"+updated.id.toStdString()+"?v="+updated.sha.toStdString()))==edit.toUtf8(),"updated note available to peers");
    relay.allowUploads(true);
    wait([](auto& s) { return s.uploads; });
    auto webNote = [&](char who, const std::string& value, const std::string& replace, bool note) {
        http::request request(http::method::post,base+"/upload?name=note.txt");
        request.headers().add("X-Riwo-Client",std::string(32,who));
        request.headers().add("X-Riwo-Item",std::string(32,'c'));
        if (note) request.headers().add("X-Riwo-Note","1");
        if (!replace.empty()) request.headers().add("X-Riwo-Replace",replace);
        request.set_body(riwo::buffer(value.data(),value.size()));
        return client.fetch(std::move(request));
    };
    check(webNote('a',"hello",{},true).status().code()==201,"create browser note");
    const auto initialNote = wait([](auto& s){return s.items.front().note=="hello";}).items.front();
    const auto digest = initialNote.sha.toStdString();
    check(webNote('b',"other",digest,true).status().code()==409,"only owner can edit browser note");
    check(webNote('a',"edited",digest,true).status().code()==201,"edit browser note");
    const auto saved = wait([](auto& s){return s.items.front().note=="edited";}).items.front();
    check(body(webNote('a',"edited",digest,true))==saved.id.toLatin1(),"retry a lost edit acknowledgement");
    check(webNote('a',"old",digest,true).status().code()==409,"no overwriting newer changes");
    check(webNote('a',"edited",saved.sha.toStdString(),false).status().code()==409,"keep browser note type");
    check(body(get("/files")).contains("\"note\":\"edited\"") &&
          body(get("/get/"+initialNote.id.toStdString()+"?v="+saved.sha.toStdString()))=="edited","browser note preserved");
    const auto binary = get("/get/"+initialNote.id.toStdString()+"?play=1&v="+saved.sha.toStdString());
    check(binary.headers().find_first("Content-Type")=="application/octet-stream",
          "query string cannot enable inline delivery for other files");
    http::request video(http::method::post,base+"/upload?name=movie.MP4");
    video.headers().add("X-Riwo-Client",std::string(32,'a'));
    const auto header = QByteArray::fromHex("000000206674797069736f6d0000020069736f6d69736f32617663316d703431");
    video.set_body(riwo::buffer(header.constData(),header.size()));
    const auto clip = body(client.fetch(std::move(video))).toStdString();
    const auto route = "/get/"+clip;
    check(body(get("/files")).contains("\"videoType\":\"video/mp4\""),"video in manifest");
    auto attachment = get(route);
    const auto disposition = attachment.headers().find_first("Content-Disposition");
    check(disposition && disposition->starts_with("attachment;"),"video download stays an attachment");
    http::request stream(http::method::get,base+route+"?play=1");
    stream.headers().add("Range","bytes=4-11");
    auto segment = client.fetch(std::move(stream));
    const auto inlineHeader = segment.headers().find_first("Content-Disposition");
    check(segment.status().code()==206 && body(segment)=="ftypisom" &&
          segment.headers().find_first("Content-Type")=="video/mp4" &&
          inlineHeader && inlineHeader->starts_with("inline;"),"inline video seek request");
    auto shareBytes = [&](const std::string& name,const QByteArray& bytes) {
        http::request request(http::method::post,base+"/upload?name="+name);
        request.headers().add("X-Riwo-Client",std::string(32,'a'));
        request.set_body(riwo::buffer(bytes.constData(),bytes.size()));
        return "/get/"+body(client.fetch(std::move(request))).toStdString();
    };
    const auto sound = shareBytes("recording.bin",QByteArray("RIFF\x10\0\0\0WAVEfmt ",16));
    http::request audio(http::method::get,base+sound+"?play=1");
    audio.headers().add("Range","bytes=8-11");
    const auto wave = client.fetch(std::move(audio));
    check(wave.status().code()==206 && body(wave)=="WAVE" && wave.headers().find_first("Content-Type")=="audio/wav" &&
          get(sound).headers().find_first("Content-Type")=="application/octet-stream" &&
          body(get("/files")).contains("\"audioType\":\"audio/wav\""),"audio range playback and attachment");
    const auto pdf = shareBytes("page.bin","%PDF-1.5\n");
    check(body(get("/files")).contains("\"pdfFile\":true") &&
          get(pdf+"?play=1").headers().find_first("Content-Type")=="application/octet-stream","PDF is never served inline");
    const auto playlist = shareBytes("track.mp3","#EXTM3U\nhttps://example.invalid/file.mp3");
    check(get(playlist+"?play=1").headers().find_first("Content-Type")=="application/octet-stream",
          "audio suffix alone does not make a playlist playable");
    auto chunk = [&](std::string range, char owner = 'c') {
        http::request req(range.empty() ? http::method::get : http::method::post,base+"/upload?name=parts.bin");
        req.headers().add("X-Riwo-Client",std::string(32,owner));
        req.headers().add("X-Riwo-Item",std::string(32,'1'));
        if (!range.empty()) {
            req.headers().add("Content-Range",range);
            req.set_body(riwo::buffer("abc",3));
        }
        return client.fetch(std::move(req));
    };
    auto first = chunk("bytes 0-2/6");
    check(first.status().code()==202 && body(first)=="3","acknowledge committed prefix");
    relay.allowUploads(true);
    barrier(2);
    check(body(chunk("")).contains("\"offset\":3") && body(chunk("",'d')).contains("\"offset\":0") &&
          !body(get("/files")).contains("parts.bin"),"private pending upload");
    check(chunk("bytes 0-2/6").status().code()==409 && chunk("bytes 3-5/8").status().code()==409 &&
          chunk("bytes 3-4/6").status().code()==400,"reject overlap, total change and invalid length");
    const auto final = chunk("bytes 3-5/6");
    check(final.status().code()==201 && body(get("/get/"+body(final).toStdString()))=="abcabc" &&
          body(chunk("")).contains(body(final)),"resume and recover lost final acknowledgement");
    auto receiveLimit = std::make_shared<drop::Bandwidth>();
    receiveLimit->set(1024);
    auto sendLimit = std::make_shared<drop::Bandwidth>();
    sendLimit->set(1024);
    relay.setLimits(receiveLimit,sendLimit);
    const auto startUpload = std::chrono::steady_clock::now();
    const auto paced = upload(false);
    const auto startDownload = std::chrono::steady_clock::now();
    check(paced.status().code()==201 && startDownload-startUpload>400ms,"pace incoming uploads");
    check(body(get("/get/"+body(paced).toStdString()))==bytes &&
          std::chrono::steady_clock::now()-startDownload>400ms,"pace outgoing file data");
    receiveLimit->set(0);
    sendLimit->set(0);
    relay.listen("127.0.0.1",0s);
    auto permanent = wait([&](auto& s){return !s.link.isEmpty() && s.link.toStdString()!=base;});
    base = permanent.link.toStdString();
    check(permanent.expires==std::chrono::steady_clock::time_point::max() &&
          get("/files").status().code()==200,"permanent link has no timeout");
    drop::Bindings both{"127.0.0.1","ethernet",{"127.0.0.1","127.0.1.1"}};
    relay.listen(both,1s,false,0,false,true);
    auto renewed = wait([&](auto& s) { return s.link.toStdString() != base; });
    check(!renewed.link.isEmpty() && !renewed.uploads && !renewed.clients, "rotate");
    check(renewed.lan.size()==2,"both App listeners started");
    both.web = "127.0.1.1";
    both.adapterId = "wifi";
    relay.rebind(renewed.discoveryId,both);
    auto moved = wait([](auto& s){ return s.address=="127.0.1.1"; });
    check(moved.expires==renewed.expires && moved.lan==renewed.lan,"web switch keeps App ports and deadline");
    const auto expired = wait([](auto& s) { return !s.running(); });
    check(expired.lan.isEmpty() && expired.link.isEmpty(),"deadline closes all App and web endpoints");
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}

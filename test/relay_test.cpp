#include "relay.h"
#include <riwo/websocket/client.h>
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QFile>
#include <QTemporaryDir>
#include <algorithm>
#include <condition_variable>
#include <iostream>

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

int main(int argc, char** argv)
try {
    QCoreApplication app(argc, argv);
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
    check(body(get("")).contains("Riwo Drop"), "receiver resource");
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
        check(preparations==1,"one disk snapshot for repeated pending and published paths");
    }
    check(source.remove(), "remove fixture after snapshot");
    check(live.read<std::string>().body == "refresh", "WebSocket notification");
    check(item.sha.toLatin1() == sha && body(get("/files")).contains(sha), "hash");
    check(!item.textFile && !item.imageFile && body(get("/files")).contains("\"imageFile\":false"),
          "binary shares disable preview");
    std::string path = "/get/" + item.id.toStdString();
    auto file = get(path);
    check(file.status().code() == 200 && body(file) == bytes, "binary download");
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
          body(get("/get/"+updated.id.toStdString()))==edit.toUtf8(),"updated note available to peers");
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
          body(get("/get/"+initialNote.id.toStdString()))=="edited","browser note preserved");
    const auto binary = get("/get/"+initialNote.id.toStdString()+"?play=1");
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

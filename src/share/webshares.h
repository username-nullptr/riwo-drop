#pragma once
#include <QJsonArray>
#include <QStringList>
#include <algorithm>
#include <chrono>
#include <map>
#include <set>
#include <utility>

namespace drop {
// One owner may have several tabs. Only the tabs offering a given file
// can serve its blocks. Stored uploads can be kept alive by any owner tab.
template<class Peer>
class WebShares {
    using Clock = std::chrono::steady_clock;
    static constexpr auto reconnectGrace = std::chrono::seconds(2);
    static constexpr auto pollingGrace = std::chrono::seconds(20);
    struct Share {
        QString owner;
        bool onDemand;
        Clock::time_point expires;
    };
    std::map<QString,Share> shares;
    std::map<Peer,QString> peers;
    std::map<Peer,std::set<QString>> serving;
public:
    const auto& clients() const { return peers; }
    const auto& publications() const { return shares; }
    bool contains(const QString& id) const { return shares.contains(id); }
    bool owns(const QString& id,const QString& owner) const {
        const auto it = shares.find(id);
        return it!=shares.end() && it->second.owner==owner;
    }
    void publish(const QString& id,const QString& owner,bool onDemand,Clock::time_point now = Clock::now()) {
        shares[id] = {owner,onDemand,now+(onDemand ? reconnectGrace : pollingGrace)};
    }
    void remove(const QString& id) {
        for (auto& [peer,ids] : serving) ids.erase(id);
        shares.erase(id);
    }
    void clear() {
        shares.clear();
        serving.clear();
    }
    void connect(const Peer& peer) { peers.emplace(peer,QString{}); }
    void bind(const Peer& peer,const QString& owner) { peers.at(peer) = owner; }
    const auto& offer(const Peer& peer,const QJsonArray& files) {
        auto& ids = serving[peer];
        ids.clear();
        for (const auto& value : files) {
            const auto id = value.toString();
            if (owns(id,peers.at(peer))) ids.insert(id);
        }
        return ids;
    }
    bool serves(const Peer& peer,const QString& id) const {
        const auto it = serving.find(peer);
        return it!=serving.end() && it->second.contains(id) && owns(id,peers.at(peer));
    }
    Peer provider(const QString& id) const {
        for (const auto& [peer,ids] : serving)
            if (ids.contains(id) && owns(id,peers.at(peer))) return peer;
        return {};
    }
    bool disconnect(const Peer& peer, Clock::time_point now = Clock::now()) {
        serving.erase(peer);
        const auto it = peers.find(peer);
        if (it==peers.end()) return false;
        for (auto& [id,share] : shares)
            if (share.owner==it->second) share.expires = now+reconnectGrace;
        peers.erase(it);
        return true;
    }
    auto detach() {
        serving.clear();
        for (auto& [id,share] : shares) share.expires = Clock::now()+reconnectGrace;
        return std::exchange(peers,{});
    }
    QStringList expired(Clock::time_point now) const {
        QStringList ids;
        for (const auto& [id,share] : shares) {
            if (share.expires<=now && std::ranges::none_of(peers,[&](const auto& peer) {
                return peer.second==share.owner && (!share.onDemand || serves(peer.first,id));
            })) ids.append(id);
        }
        return ids;
    }
};
} // namespace drop

#pragma once
#include <QColor>
#include <QString>
#include <array>

namespace drop {
enum class Scene { Day, Dusk, Night };
enum class Motif {
    Alps, Windmill, Blossom, Sailboats,
    Desert, Temple, Bridge, Wheat,
    Observatory, Beacon, City, Forest
};

struct Theme {
    QString name;
    Scene scene;
    Motif motif;
    bool dark() const { return scene==Scene::Night; }
    QColor base, panel, field, line, border, tint, hover;
    QColor ink, text, muted, accent, focus, brand;
    QColor sky, horizon;
    std::array<QColor,4> layers; // Distant scenery through foreground.
};

// Names are stable settings and web identifiers. Display names live in SettingsPage.
inline const Theme themes[] = {
    {
        .name="Light", .scene=Scene::Day, .motif=Motif::Alps,
        .base="#eff5fc", .panel="#ffffff", .field="#f5f8ff", .line="#d7e4f4",
        .border="#b0c5e0", .tint="#dbeaff", .hover="#eaf3ff",
        .ink="#102b4a", .text="#314e70", .muted="#506987",
        .accent="#1250a4", .focus="#2670ce", .brand="#1c61c6",
        .sky="#53b7f5", .horizon="#fff7dc", .layers={"#95c7ea","#578ccc","#275ba4","#143965"}
    },
    {
        .name="Mint", .scene=Scene::Day, .motif=Motif::Windmill,
        .base="#edf6ed", .panel="#fcfffb", .field="#f4f9f2", .line="#d6e6d6",
        .border="#aac9b4", .tint="#d9efda", .hover="#e8f6e7",
        .ink="#173827", .text="#315543", .muted="#4f6a5a",
        .accent="#12613b", .focus="#237e4e", .brand="#18734a",
        .sky="#6cd7cd", .horizon="#fffac6", .layers={"#b2d96b","#73ba69","#36956a","#15594b"}
    },
    {
        .name="Peach", .scene=Scene::Day, .motif=Motif::Blossom,
        .base="#fff3f1", .panel="#fffffe", .field="#fff7f5", .line="#f1dcd9",
        .border="#e2b6b4", .tint="#ffdfde", .hover="#ffebe9",
        .ink="#49202c", .text="#6b3a45", .muted="#865760",
        .accent="#a33046", .focus="#c24560", .brand="#b33752",
        .sky="#fda2b9", .horizon="#fff5d6", .layers={"#f3acaa","#de787f","#b84865","#772c50"}
    },
    {
        .name="Lagoon", .scene=Scene::Day, .motif=Motif::Sailboats,
        .base="#e9f7f9", .panel="#fbffff", .field="#f1fafa", .line="#cae5e9",
        .border="#9bcbd0", .tint="#cef1f3", .hover="#e0f6f7",
        .ink="#103440", .text="#245562", .muted="#456c78",
        .accent="#006478", .focus="#058296", .brand="#007386",
        .sky="#3cbadf", .horizon="#fffbd9", .layers={"#71d7cf","#22acba","#047c9d","#09516c"}
    },
    {
        .name="Dusk", .scene=Scene::Dusk, .motif=Motif::Desert,
        .base="#efd0bb", .panel="#fff3e7", .field="#fae4d1", .line="#e6c1a7",
        .border="#d39c7b", .tint="#ffd4b7", .hover="#ffe2c9",
        .ink="#442320", .text="#663626", .muted="#825038",
        .accent="#963313", .focus="#b8491e", .brand="#ae3d17",
        .sky="#ec6351", .horizon="#ffd97d", .layers={"#f29c4d","#dc6235","#af3430","#69202b"}
    },
    {
        .name="Violet", .scene=Scene::Dusk, .motif=Motif::Temple,
        .base="#dfcfe9", .panel="#fbf2ff", .field="#f2e4f6", .line="#dac3e4",
        .border="#b694ca", .tint="#eacff8", .hover="#f3dcfd",
        .ink="#321e49", .text="#513662", .muted="#6e4d80",
        .accent="#702b91", .focus="#9146b1", .brand="#803ba3",
        .sky="#8454c6", .horizon="#ffc5a9", .layers={"#d58cba","#ac64ad","#733e92","#412569"}
    },
    {
        .name="Twilight", .scene=Scene::Dusk, .motif=Motif::Bridge,
        .base="#c6d4e9", .panel="#f0f5ff", .field="#e1ebfa", .line="#bdcde6",
        .border="#91a9cc", .tint="#cadffe", .hover="#d8e8ff",
        .ink="#142a4c", .text="#304665", .muted="#445b7c",
        .accent="#204b93", .focus="#325fb6", .brand="#2a58a6",
        .sky="#506bb8", .horizon="#ffa58d", .layers={"#b296b3","#767fb2","#44598d","#243764"}
    },
    {
        .name="Harvest", .scene=Scene::Dusk, .motif=Motif::Wheat,
        .base="#f2dba7", .panel="#fff8df", .field="#f9edc9", .line="#e8d19a",
        .border="#c8a361", .tint="#ffe4a4", .hover="#ffedbd",
        .ink="#3d2b17", .text="#644620", .muted="#795723",
        .accent="#84450a", .focus="#a4590b", .brand="#955008",
        .sky="#e69033", .horizon="#ffee91", .layers={"#ecb53b","#cf8321","#9d5618","#583215"}
    },
    {
        .name="Dark", .scene=Scene::Night, .motif=Motif::Observatory,
        .base="#0e1121", .panel="#191e35", .field="#12172a", .line="#2d3654",
        .border="#4d5882", .tint="#333970", .hover="#2a3054",
        .ink="#f4f5ff", .text="#d5dcfa", .muted="#a8b4da",
        .accent="#bcbaff", .focus="#9b98ff", .brand="#6155df",
        .sky="#17195b", .horizon="#9876f2", .layers={"#705cce","#5044ab","#302d7a","#141642"}
    },
    {
        .name="Ocean", .scene=Scene::Night, .motif=Motif::Beacon,
        .base="#081922", .panel="#102732", .field="#0b1f2a", .line="#233f50",
        .border="#406177", .tint="#14445a", .hover="#193846",
        .ink="#e6f8ff", .text="#c7e3f0", .muted="#95b9ca",
        .accent="#73dbfc", .focus="#49bfef", .brand="#086f9c",
        .sky="#092e55", .horizon="#20c5cd", .layers={"#238aa8","#186087","#103b64","#081e3b"}
    },
    {
        .name="Rose", .scene=Scene::Night, .motif=Motif::City,
        .base="#20101d", .panel="#321b2d", .field="#281424", .line="#55304b",
        .border="#774b6b", .tint="#602442", .hover="#492237",
        .ink="#fff0f7", .text="#fbd2e7", .muted="#d4a9c2",
        .accent="#ff9fc7", .focus="#ff79ae", .brand="#bd3269",
        .sky="#3a164d", .horizon="#ff5991", .layers={"#b2397a","#822568","#4e1b50","#270f36"}
    },
    {
        .name="Aurora", .scene=Scene::Night, .motif=Motif::Forest,
        .base="#0a1a19", .panel="#122b28", .field="#0d2120", .line="#23443f",
        .border="#3f6b60", .tint="#174c40", .hover="#1c3b35",
        .ink="#ebfff7", .text="#c4eadc", .muted="#9cc6b8",
        .accent="#72edbd", .focus="#47dba4", .brand="#087657",
        .sky="#0b2841", .horizon="#53edbe", .layers={"#349e93","#187779","#0c4a51","#07272e"}
    }
};

inline const Theme* findTheme(const QString& name)
{
    for (const auto& theme : themes)
        if (theme.name==name) return &theme;
    return nullptr;
}
} // namespace drop

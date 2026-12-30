#pragma once
#include <QList>
#include <QString>

namespace drop {
struct Language {
    QString code, name, model;
};

// Each supported interface language must also have an offline OCR model.
inline const QList<Language> languages{
    {"zh_CN","简体中文","chi_sim"}, {"zh_TW","繁體中文","chi_tra"}, {"en","English","eng"},
    {"de","Deutsch","deu"}, {"es","Español","spa"}, {"fr","Français","fra"}, {"it","Italiano","ita"},
    {"pt_BR","Português (Brasil)","por"}, {"tr","Türkçe","tur"}, {"ru","Русский","rus"},
    {"ja","日本語","jpn"}, {"ko","한국어","kor"}
};
} // namespace drop

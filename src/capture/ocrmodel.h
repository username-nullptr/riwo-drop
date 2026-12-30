#pragma once
#include <QString>
#define ORT_API_MANUAL_INIT
#include <onnxruntime_cxx_api.h>

namespace drop {
// All CPU sessions use the runtime next to the application. Never search PATH.
class OcrModel {
public:
    explicit OcrModel(const QString& fileName);
    Ort::Value run(Ort::Value& tensor);
    QStringList alphabet() const;

private:
    Ort::Session session_;
    Ort::AllocatedStringPtr input_, output_;
};
} // namespace drop

#include "ocrmodel.h"
#include <QCoreApplication>
#include <QDir>
#include <QLibrary>
#include <stdexcept>

namespace drop {
namespace {
Ort::Session openModel(const QString& fileName)
{
    static const QDir dir(QCoreApplication::applicationDirPath()+"/ocr");
    static const bool ready = [] {
#ifdef Q_OS_WIN
        static QLibrary runtime(dir.filePath("onnxruntime.dll"));
#else
        static QLibrary runtime(dir.filePath("libonnxruntime.so.1.22.0"));
#endif
        runtime.setLoadHints(QLibrary::PreventUnloadHint);
        const auto getBase = reinterpret_cast<decltype(&OrtGetApiBase)>(runtime.resolve("OrtGetApiBase"));
        if (!getBase) return false;
        const auto api = getBase()->GetApi(ORT_API_VERSION);
        if (!api) return false;
        Ort::InitApi(api);
        return true;
    }();
    if (!ready) throw std::runtime_error("Cannot load bundled ONNX Runtime");
    static Ort::Env env(ORT_LOGGING_LEVEL_WARNING,"RiwoDrop");
    Ort::SessionOptions options;
    options.SetIntraOpNumThreads(3);
    options.AddConfigEntry("session.intra_op.allow_spinning","0");
#ifdef Q_OS_WIN
    const auto path = dir.filePath(fileName).toStdWString();
#else
    const auto path = QFile::encodeName(dir.filePath(fileName)).toStdString();
#endif
    return Ort::Session(env,path.c_str(),options);
}
} // namespace

OcrModel::OcrModel(const QString& fileName)
    : session_(openModel(fileName)),
      input_(session_.GetInputNameAllocated(0,Ort::AllocatorWithDefaultOptions{})),
      output_(session_.GetOutputNameAllocated(0,Ort::AllocatorWithDefaultOptions{}))
{}

Ort::Value OcrModel::run(Ort::Value& tensor)
{
    const char* input = input_.get();
    const char* output = output_.get();
    // Keep small inference buffers hot. Do not retain the high-water mark of
    // a large screenshot for the remaining lifetime of the desktop process.
    Ort::RunOptions options;
    if (tensor.GetTensorTypeAndShapeInfo().GetElementCount()>3*256*1024)
        options.AddConfigEntry("memory.enable_memory_arena_shrinkage","cpu:0");
    auto result = session_.Run(options,&input,&tensor,1,&output,1);
    return std::move(result.front());
}

QStringList OcrModel::alphabet() const
{
    auto keys = session_.GetModelMetadata().LookupCustomMetadataMapAllocated("character",Ort::AllocatorWithDefaultOptions{});
    if (!keys) throw std::runtime_error("Missing PP-OCR alphabet");
    auto values = QString::fromUtf8(keys.get()).split('\n');
    // Some exports terminate the last entry with a newline.
    if (values.last().isEmpty()) values.removeLast();
    values.prepend(""); // CTC blank
    values.append(" ");
    return values;
}
} // namespace drop

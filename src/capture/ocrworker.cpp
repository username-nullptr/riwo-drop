// Private Windows subprocess. Keep Tesseract's static CRT and any native
// recognition failures outside the Qt application.
#include <tesseract/baseapi.h>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <io.h>
#include <map>
#include <memory>
#include <string>
#include <vector>

int main()
{
    _setmode(_fileno(stdin),_O_BINARY);
    _setmode(_fileno(stdout),_O_BINARY);
    std::map<std::string,tesseract::TessBaseAPI> engines;
    // Frames use native uint32s on both sides of the local pipe.
    uint32_t header[4];
    while (std::fread(header,sizeof(header),1,stdin)==1) {
        const auto [width,height,stride,length] = header;
        if (!width || !height || stride<width || stride>width+3 ||
            uint64_t(stride)*height>128*1024*1024 || !length || length>256) return 1;
        std::string models(length,' ');
        std::vector<unsigned char> pixels(size_t(stride)*height);
        if (std::fread(models.data(),length,1,stdin)!=1 ||
            std::fread(pixels.data(),pixels.size(),1,stdin)!=1 ||
            models.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ_+")!=std::string::npos)
            return 1;
        // One multilingual reader and at most five script-specific readers.
        if (!engines.contains(models) && engines.size()>=6) return 1;
        auto [it,created] = engines.try_emplace(models);
        auto& engine = it->second;
        if (created) {
            if (engine.Init("tessdata",models.c_str())!=0) return 2;
            engine.SetPageSegMode(tesseract::PSM_SINGLE_BLOCK);
            engine.SetVariable("textord_noise_rejrows","0");
            engine.SetVariable("textord_noise_rejwords","0");
        }
        engine.SetImage(pixels.data(),width,height,1,stride);
        std::unique_ptr<char[]> text(engine.GetTSVText(0));
        engine.Clear();
        if (!text) return 3;
        const uint32_t size = static_cast<uint32_t>(std::strlen(text.get()));
        if (std::fwrite(&size,sizeof(size),1,stdout)!=1 ||
            std::fwrite(text.get(),1,size,stdout)!=size || std::fflush(stdout)) return 4;
    }
    return 0;
}

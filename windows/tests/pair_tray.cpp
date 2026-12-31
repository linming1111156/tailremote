#include "direct/PairTray.h"
#include "I18n.h"
#include <windows.h>
#include <thread>

int wmain(int argc, wchar_t** argv) {
    if (argc != 3 && argc != 4) return 2;
    auto language = argc == 4 ? tv::i18n::toUtf8(argv[3]) : "system";
    std::atomic_bool quitting = false;
    std::thread worker([&] { tv::runPairTray(quitting, uint16_t(_wtoi(argv[1])), argv[2], language); });
    while (GetFileAttributesW(argv[2]) != INVALID_FILE_ATTRIBUTES) Sleep(100);
    quitting = true;
    worker.join();
    return 0;
}

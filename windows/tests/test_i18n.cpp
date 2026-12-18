#include "I18n.h"

#include <cstdio>
#include <cstdlib>
#include <string>
#include <string_view>

using namespace tv::i18n;

static int g_checks = 0;

#define CHECK(cond)                                                                      \
    do {                                                                                 \
        ++g_checks;                                                                      \
        if (!(cond)) {                                                                   \
            std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);         \
            std::exit(1);                                                                \
        }                                                                                \
    } while (0)

static void testAllLocalesAndKeys() {
    constexpr const char* kLocales[] = {
        "en", "zh-Hans", "zh-Hant", "ja", "ko", "de", "fr", "es", "pt"
    };
    const size_t keyCount = static_cast<size_t>(Key::Count);
    const size_t localizedCount = static_cast<size_t>(Key::DirectStatusNoInterface);

    for (const char* lang : kLocales) {
        CHECK(isSupportedLanguage(lang));
        for (size_t k = 0; k < keyCount; ++k) {
            const Key key = static_cast<Key>(k);
            const std::wstring val = tr(lang, key);
            CHECK(!val.empty());
            const std::string utf8 = toUtf8(val);
            CHECK(!utf8.empty());
            CHECK(toWide(utf8) == val);

            if (k >= localizedCount && std::string_view(lang) != "en") {
                CHECK(val == tr("en", key));
            }
        }
    }

    CHECK(toUtf8(tr("en", Key::AppTitle)) == "TailRemote");
    CHECK(toUtf8(tr("en", Key::DirectPortHint)) == "1024\xE2\x80\x93" "65535 (excluding 7443 and 17581)");
    CHECK(toUtf8(tr("en", Key::AiTailscaleFailed)) == "Tailscale connection hit an unexpected issue.");
    CHECK(toUtf8(tr("zh-Hans", Key::BtnCopyLink)) == "\xE5\xA4\x8D\xE5\x88\xB6\xE9\x93\xBE\xE6\x8E\xA5");
    CHECK(toUtf8(tr("zh-Hant", Key::BtnCopyLink)) == "\xE8\xA4\x87\xE8\xA3\xBD\xE9\x80\xA3\xE7\xB5\x90");
    CHECK(toUtf8(tr("ja", Key::TrayQuit)) == "\xE7\xB5\x82\xE4\xBA\x86");
    CHECK(toUtf8(tr("ko", Key::TrayQuit)) == "\xEC\xA2\x85\xEB\xA3\x8C");
    CHECK(toUtf8(tr("de", Key::TrayQuit)) == "Beenden");
    CHECK(toUtf8(tr("fr", Key::TrayQuit)) == "Quitter");
    CHECK(toUtf8(tr("es", Key::TrayQuit)) == "Salir");
    CHECK(toUtf8(tr("pt", Key::TimeDayAgoFmt)) == "h\xC3\xA1 {n} d");
    // Each Direct passcode key sits at the same blob index in every language.
    CHECK(toUtf8(tr("zh-Hans", Key::DirectPasscodeTooltip)) == "\xE4\xBF\xAE\xE6\x94\xB9\xE5\x8F\xA3\xE4\xBB\xA4");
    CHECK(toUtf8(tr("zh-Hant", Key::DirectPasscodeTooltip)) == "\xE4\xBF\xAE\xE6\x94\xB9\xE5\xAF\x86\xE7\xA2\xBC");
    CHECK(toUtf8(tr("ja", Key::DirectPasscodeTooltip)) == "\xE3\x83\x91\xE3\x82\xB9\xE3\x82\xB3\xE3\x83\xBC\xE3\x83\x89\xE3\x82\x92\xE5\xA4\x89\xE6\x9B\xB4");
    CHECK(toUtf8(tr("ko", Key::DirectPasscodeTooltip)) == "\xEC\x95\x94\xED\x98\xB8 \xEB\xB3\x80\xEA\xB2\xBD");
    CHECK(toUtf8(tr("de", Key::DirectPasscodeTooltip)) == "Passcode \xC3\xA4ndern");
    CHECK(toUtf8(tr("fr", Key::DirectPasscodeTooltip)) == "Modifier le code");
    CHECK(toUtf8(tr("es", Key::DirectPasscodeTooltip)) == "Cambiar c\xC3\xB3" "digo");
    CHECK(toUtf8(tr("pt", Key::DirectPasscodeTooltip)) == "Alterar c\xC3\xB3" "digo");
    CHECK(toUtf8(tr("zh-Hans", Key::DirectRegenerateBtn)) == "\xE9\x9A\x8F\xE6\x9C\xBA\xE7\x94\x9F\xE6\x88\x90");

    CHECK(tr("en", Key::Count).empty());
    CHECK(tr("zh-Hans", Key::Count).empty());
    CHECK(tr("pt", static_cast<Key>(9999)).empty());
    CHECK(tr("unknown-locale", Key::AppTitle) == tr("en", Key::AppTitle));
    CHECK(tr("", Key::AppTitle) == tr("en", Key::AppTitle));
    CHECK(tr("system", Key::AppTitle) == tr("en", Key::AppTitle));
}

static void testPreferencesAndFormat() {
    CHECK(allOptions().size() == 10);
    CHECK(!isSupportedLanguage("system"));
    CHECK(!isSupportedLanguage("xx"));
    CHECK(normalizePreference("") == "system");
    CHECK(normalizePreference("SYSTEM") == "system");
    CHECK(normalizePreference("zh-TW") == "zh-Hant");
    CHECK(normalizePreference("zh_hk") == "zh-Hant");
    CHECK(normalizePreference("zh-CN") == "zh-Hans");
    CHECK(normalizePreference("ja-JP") == "ja");
    CHECK(normalizePreference("ko-KR") == "ko");
    CHECK(normalizePreference("de-DE") == "de");
    CHECK(normalizePreference("fr-FR") == "fr");
    CHECK(normalizePreference("es-MX") == "es");
    CHECK(normalizePreference("pt-BR") == "pt");
    CHECK(normalizePreference("en-US") == "en");
    CHECK(normalizePreference("xx-YY") == "system");
    CHECK(resolveLanguage("ja-JP") == "ja");

    const std::wstring formatted = format(tr("en", Key::StatusConnectedFmt), L"{n}", L"3");
    CHECK(toUtf8(formatted) == "3 connected");
}

int main() {
    testAllLocalesAndKeys();
    testPreferencesAndFormat();
    std::printf("test_i18n: %d checks passed\n", g_checks);
    return 0;
}

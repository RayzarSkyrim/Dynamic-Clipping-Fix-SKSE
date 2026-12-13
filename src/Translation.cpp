// Menu translations: JSON files in Data/SKSE/Plugins/Translations/DynamicClippingFix/.
//
// File format (UTF-8):
// {
//   "language": "日本語",
//   "strings": { "English text": "translated text", ... }
// }
#include "PCH.h"
#include "DCF.h"

namespace DCF
{
	namespace I18n
	{
		namespace
		{
			using Table = std::unordered_map<std::string, std::string>;

			// Tables are never freed, so a string handed out by T() stays valid on every thread
			// even after the language changes.
			std::mutex                             g_loadLock;
			std::vector<Language>                  g_languages{ { "en", "English" } };
			std::map<std::string, std::unique_ptr<Table>> g_tables;
			std::atomic<const Table*>              g_current{ nullptr };
			std::atomic<std::size_t>               g_currentIndex{ 0 };

			const std::filesystem::path kFolder = "Data/SKSE/Plugins/Translations/DynamicClippingFix";
		}

		void Load()
		{
			std::scoped_lock l(g_loadLock);
			std::error_code  ec;
			if (!std::filesystem::is_directory(kFolder, ec)) {
				logger::info("Translations: no folder {} - English only", kFolder.generic_string());
				return;
			}
			std::vector<Language> found;
			for (auto& entry : std::filesystem::directory_iterator(kFolder, ec)) {
				if (!entry.is_regular_file() || entry.path().extension() != ".json") {
					continue;
				}
				const auto code = entry.path().stem().string();
				if (code == "en" || g_tables.contains(code)) {
					continue;
				}
				std::ifstream in(entry.path(), std::ios::binary);
				std::string   text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
				if (text.size() >= 3 && static_cast<unsigned char>(text[0]) == 0xEF && static_cast<unsigned char>(text[1]) == 0xBB &&
					static_cast<unsigned char>(text[2]) == 0xBF) {
					text.erase(0, 3);  // UTF-8 byte order mark
				}
				rapidjson::Document doc;
				doc.Parse(text.c_str());
				if (doc.HasParseError() || !doc.IsObject() || !doc.HasMember("strings") || !doc["strings"].IsObject()) {
					logger::warn("Translations: {} is not a valid translation file - skipped", entry.path().filename().string());
					continue;
				}
				auto table = std::make_unique<Table>();
				for (auto it = doc["strings"].MemberBegin(); it != doc["strings"].MemberEnd(); ++it) {
					if (it->value.IsString() && it->value.GetStringLength() > 0) {
						table->emplace(it->name.GetString(), it->value.GetString());
					}
				}
				std::string name = code;
				if (doc.HasMember("language") && doc["language"].IsString() && doc["language"].GetStringLength() > 0) {
					name = doc["language"].GetString();
				}
				logger::info("Translations: {} ({}) - {} strings", name, code, table->size());
				g_tables.emplace(code, std::move(table));
				found.push_back({ code, name });
			}
			std::sort(found.begin(), found.end(), [](auto& a, auto& b) { return a.name < b.name; });
			g_languages.resize(1);
			g_languages.insert(g_languages.end(), found.begin(), found.end());
		}

		const std::vector<Language>& Languages()
		{
			return g_languages;
		}

		void Select(const std::string& a_code)
		{
			std::scoped_lock l(g_loadLock);
			for (std::size_t i = 0; i < g_languages.size(); ++i) {
				if (g_languages[i].code == a_code) {
					auto it = g_tables.find(a_code);
					g_current = it != g_tables.end() ? it->second.get() : nullptr;
					g_currentIndex = i;
					return;
				}
			}
			g_current = nullptr;
			g_currentIndex = 0;
		}

		std::string Current()
		{
			std::scoped_lock l(g_loadLock);
			return g_languages[std::min(g_currentIndex.load(), g_languages.size() - 1)].code;
		}

		const char* T(const char* a_english)
		{
			if (const auto* table = g_current.load(); table && a_english) {
				if (auto it = table->find(a_english); it != table->end()) {
					return it->second.c_str();
				}
			}
			return a_english;
		}

		std::string T(const std::string& a_english)
		{
			return T(a_english.c_str());
		}

		std::string L(const char* a_english)
		{
			const std::string_view label(a_english);
			if (const auto pos = label.find("##"); pos != std::string_view::npos) {
				const std::string visible(label.substr(0, pos));
				return std::string(visible.empty() ? "" : T(visible.c_str())) + std::string(label.substr(pos));
			}
			return std::string(T(a_english)) + "###" + a_english;
		}
	}
}

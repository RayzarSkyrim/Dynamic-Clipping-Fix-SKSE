// Menu translations: JSON files in Data/SKSE/Plugins/Translations/DynamicClippingFix/.
//
// Every *.json file in that folder is a language; nothing has to be registered anywhere. The file
// name (without .json) is the language code saved in the INI, and the folder is read again each
// time the Language list is opened, so new or edited files show up without restarting the game.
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

			struct FileStamp
			{
				std::filesystem::file_time_type time{};
				std::uintmax_t                  size = 0;
				bool operator==(const FileStamp&) const = default;
			};

			struct Loaded
			{
				std::string name;
				Table*      table = nullptr;
				FileStamp   stamp;
			};

			std::mutex                          g_lock;
			std::vector<std::unique_ptr<Table>> g_keep;  // never freed: strings from T() stay valid on every thread
			std::map<std::string, Loaded>       g_loaded;  // by language code (file name)
			std::vector<Language>               g_languages{ { "en", "English" } };
			std::string                         g_selected = "en";
			std::atomic<const Table*>           g_current{ nullptr };

			const std::filesystem::path kFolder = "Data/SKSE/Plugins/Translations/DynamicClippingFix";

			// Reads one translation file; nullopt when it is not a usable translation.
			std::optional<Loaded> ReadFile(const std::filesystem::path& a_path, const std::string& a_code)
			{
				std::ifstream in(a_path, std::ios::binary);
				std::string   text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
				if (text.size() >= 3 && static_cast<unsigned char>(text[0]) == 0xEF && static_cast<unsigned char>(text[1]) == 0xBB &&
					static_cast<unsigned char>(text[2]) == 0xBF) {
					text.erase(0, 3);  // UTF-8 byte order mark
				}
				rapidjson::Document doc;
				doc.Parse(text.c_str());
				if (doc.HasParseError() || !doc.IsObject() || !doc.HasMember("strings") || !doc["strings"].IsObject()) {
					logger::warn("Translations: {} is not a valid translation file - skipped", a_path.filename().string());
					return std::nullopt;
				}
				auto table = std::make_unique<Table>();
				for (auto it = doc["strings"].MemberBegin(); it != doc["strings"].MemberEnd(); ++it) {
					if (it->value.IsString() && it->value.GetStringLength() > 0) {
						table->emplace(it->name.GetString(), it->value.GetString());
					}
				}
				Loaded l;
				l.name = a_code;
				if (doc.HasMember("language") && doc["language"].IsString() && doc["language"].GetStringLength() > 0) {
					l.name = doc["language"].GetString();
				}
				logger::info("Translations: {} ({}) - {} strings", l.name, a_code, table->size());
				l.table = table.get();
				g_keep.push_back(std::move(table));
				return l;
			}

			// Brings the list in line with the folder: new files are read, changed files re-read,
			// removed files dropped. Caller holds g_lock.
			void ScanLocked()
			{
				std::map<std::string, std::filesystem::path> files;
				std::error_code                              ec;
				if (std::filesystem::is_directory(kFolder, ec)) {
					for (auto& entry : std::filesystem::directory_iterator(kFolder, ec)) {
						auto ext = entry.path().extension().string();
						std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
						if (entry.is_regular_file(ec) && ext == ".json") {
							const auto code = entry.path().stem().string();
							if (!code.empty() && code != "en") {  // "en" is the built-in English
								files.emplace(code, entry.path());
							}
						}
					}
				}
				for (auto it = g_loaded.begin(); it != g_loaded.end();) {
					if (!files.contains(it->first)) {
						logger::info("Translations: {} ({}) removed", it->second.name, it->first);
						it = g_loaded.erase(it);
					} else {
						++it;
					}
				}
				for (auto& [code, path] : files) {
					FileStamp stamp{ std::filesystem::last_write_time(path, ec), std::filesystem::file_size(path, ec) };
					if (auto it = g_loaded.find(code); it != g_loaded.end() && it->second.stamp == stamp) {
						continue;  // unchanged
					}
					if (auto l = ReadFile(path, code)) {
						l->stamp = stamp;
						g_loaded[code] = std::move(*l);
					} else {
						g_loaded.erase(code);
					}
				}

				g_languages.assign(1, Language{ "en", "English" });
				for (auto& [code, l] : g_loaded) {
					g_languages.push_back({ code, l.name });
				}
				std::sort(g_languages.begin() + 1, g_languages.end(), [](auto& a, auto& b) { return a.name < b.name; });
				// two files with the same language name: show their file names too
				for (std::size_t i = 1; i < g_languages.size(); ++i) {
					const auto same = std::count_if(g_languages.begin() + 1, g_languages.end(), [&](auto& o) { return o.name == g_languages[i].name; });
					if (same > 1) {
						g_languages[i].name += " (" + g_languages[i].code + ")";
					}
				}

				// keep showing the chosen language, now from its re-read file
				auto it = g_loaded.find(g_selected);
				g_current = it != g_loaded.end() ? it->second.table : nullptr;
			}
		}

		void Load()
		{
			std::scoped_lock l(g_lock);
			std::error_code  ec;
			if (!std::filesystem::is_directory(kFolder, ec)) {
				logger::info("Translations: no folder {} - English only", kFolder.generic_string());
			}
			ScanLocked();
		}

		void Rescan()
		{
			std::scoped_lock l(g_lock);
			ScanLocked();
		}

		std::vector<Language> Languages()
		{
			std::scoped_lock l(g_lock);
			return g_languages;
		}

		void Select(const std::string& a_code)
		{
			std::scoped_lock l(g_lock);
			g_selected = a_code.empty() ? "en" : a_code;
			auto it = g_loaded.find(g_selected);
			g_current = it != g_loaded.end() ? it->second.table : nullptr;
			if (it == g_loaded.end() && g_selected != "en") {
				logger::info("Translations: '{}' not found - English is shown", g_selected);
			}
		}

		std::string Current()
		{
			std::scoped_lock l(g_lock);
			return g_loaded.contains(g_selected) ? g_selected : std::string("en");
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

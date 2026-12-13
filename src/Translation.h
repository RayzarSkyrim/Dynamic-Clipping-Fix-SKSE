#pragma once
// Menu translations: JSON files in Data/SKSE/Plugins/Translations/DynamicClippingFix/, one per language.
// English text is the key, so a missing or bad entry simply shows the English original.

namespace DCF
{
	namespace I18n
	{
		struct Language
		{
			std::string code;  // file name without .json ("ja"); "en" for the built-in English
			std::string name;  // shown in the Language list ("日本語")
		};

		// Reads every *.json in the folder. Call once before the menu is registered.
		void Load();

		// Reads the folder again: new files are added, changed files re-read, removed files dropped.
		void Rescan();

		// Built-in English first, then every file found, sorted by name.
		std::vector<Language> Languages();

		// Switches the language at once (any thread). Unknown codes fall back to English.
		void Select(const std::string& a_code);
		std::string Current();

		// Plain text: the translation of a_english, or a_english itself.
		const char* T(const char* a_english);
		std::string T(const std::string& a_english);

		// Widget label: translated text with a fixed ImGui ID, so switching languages keeps the
		// widget's state. Labels that already carry "##" / "###" keep their own ID part.
		std::string L(const char* a_english);

		// std::format with a translated format string; falls back to English if the translation's
		// placeholders do not fit the arguments.
		template <class... Args>
		std::string F(const char* a_english, const Args&... a_args)
		{
			const char* fmt = T(a_english);
			try {
				return std::vformat(fmt, std::make_format_args(a_args...));
			} catch (...) {
				try {
					return std::vformat(a_english, std::make_format_args(a_args...));
				} catch (...) {
					return a_english;
				}
			}
		}
	}
}

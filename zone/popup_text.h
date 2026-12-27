#ifndef EQEMU_POPUP_TEXT_H
#define EQEMU_POPUP_TEXT_H

#include <cctype>
#include <string>
#include <vector>

// The 2001 client has no popup window.  This turns a popup's markup into chat
// lines: a break or a table row starts a new line, cells are kept apart by " | ".
namespace PopupText {

inline std::vector<std::string> Lines(const std::string& text)
{
	std::vector<std::string> lines;
	std::string              line;

	auto flush = [&]() {
		const char* blank = " \t\r\n|";
		const auto  first = line.find_first_not_of(blank);
		if (first != std::string::npos) {
			lines.push_back(line.substr(first, line.find_last_not_of(blank) - first + 1));
		}
		line.clear();
	};

	for (size_t i = 0; i < text.size(); ++i) {
		const char c = text[i];
		if (c == '\n') {
			flush();
			continue;
		}
		if (c == '<' && i + 1 < text.size() &&
		    (std::isalpha(static_cast<unsigned char>(text[i + 1])) || text[i + 1] == '/')) {
			const auto end = text.find('>', i);
			if (end != std::string::npos) {
				std::string tag;
				for (size_t t = i + 1; t < end && (std::isalpha(static_cast<unsigned char>(text[t])) || text[t] == '/'); ++t) {
					if (t > i + 1 && text[t] == '/') break; // <br/>
					tag += static_cast<char>(std::tolower(static_cast<unsigned char>(text[t])));
				}
				if (tag == "br" || tag == "tr" || tag == "/tr" || tag == "table" || tag == "/table") flush();
				else if (tag == "/td") line += " | ";
				i = end;
				continue;
			}
		}
		if (c == '&') {
			static const struct { const char* name; char is; } entities[] = {
				{ "&nbsp;", ' ' }, { "&amp;", '&' }, { "&lt;", '<' }, { "&gt;", '>' }, { "&quot;", '"' },
			};
			bool found = false;
			for (const auto& e : entities) {
				const std::string name = e.name;
				if (text.compare(i, name.size(), name) == 0) {
					line += e.is;
					i += name.size() - 1;
					found = true;
					break;
				}
			}
			if (found) continue;
		}
		line += c;
	}
	flush();
	return lines;
}

} // namespace PopupText

#endif

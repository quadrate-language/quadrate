#include "lsp_input.h"
#include <algorithm>
#include <cerrno>
#include <cstring>
#include <unistd.h>

bool LspInput::fill() {
	if (buffered()) {
		return true;
	}
	if (ended_) {
		return false;
	}
	buffer_.resize(65536);
	position_ = 0;
	ssize_t got;
	do {
		got = ::read(STDIN_FILENO, buffer_.data(), buffer_.size());
	} while (got < 0 && errno == EINTR);
	buffer_.resize(got > 0 ? static_cast<size_t>(got) : 0);
	ended_ = got <= 0;
	return !ended_;
}

bool LspInput::readLine(std::string& line) {
	line.clear();
	bool any = false;
	while (fill()) {
		any = true;
		const size_t end = buffer_.find('\n', position_);
		if (end != std::string::npos) {
			line.append(buffer_, position_, end - position_);
			position_ = end + 1;
			return true;
		}
		line.append(buffer_, position_);
		position_ = buffer_.size();
	}
	return any;
}

size_t LspInput::read(char* data, size_t size) {
	size_t total = 0;
	while (total < size && fill()) {
		const size_t chunk = std::min(size - total, buffer_.size() - position_);
		memcpy(data + total, buffer_.data() + position_, chunk);
		position_ += chunk;
		total += chunk;
	}
	return total;
}

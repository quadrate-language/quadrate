#ifndef QUADLSP_LSP_INPUT_H
#define QUADLSP_LSP_INPUT_H

#include <cstddef>
#include <string>

// Buffered standard input that can tell whether a read would block. std::cin and stdio cannot:
// what they have already buffered is invisible to poll().
class LspInput {
public:
	// Whether bytes already read from the descriptor are still to be consumed
	bool buffered() const {
		return position_ < buffer_.size();
	}

	bool ended() const {
		return ended_ && !buffered();
	}

	// Read up to and excluding the next '\n'. Returns false at the end of the input.
	bool readLine(std::string& line);

	// Read `size` bytes, or fewer if the input ends first. Returns the number read.
	size_t read(char* data, size_t size);

private:
	// Read more from the descriptor once the buffer is used up. Returns false at the end.
	bool fill();

	std::string buffer_;
	size_t position_ = 0;
	bool ended_ = false;
};

#endif // QUADLSP_LSP_INPUT_H

#!/bin/bash
# Start the ProperDocs development server with Quadrate syntax highlighting

set -e

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
cd "$SCRIPT_DIR"

# Create venv if it doesn't exist
if [ ! -d ".venv" ]; then
    echo "Creating virtual environment..."
    python -m venv .venv
fi

# Activate venv
source .venv/bin/activate

# Install dependencies if needed
if ! python -c "import properdocs" 2>/dev/null; then
    echo "Installing dependencies..."
    pip install -q --require-hashes -r requirements.lock
fi

# Install Quadrate lexer if needed
if ! python -c "from quadrate_lexer import QuadrateLexer" 2>/dev/null; then
    echo "Installing Quadrate syntax highlighter..."
    pip install -q --no-deps --no-build-isolation -e pygments-quadrate
fi

echo "Starting ProperDocs server..."
echo "Open http://0.0.0.0:8000 in your browser"
echo ""

properdocs serve -a 0.0.0.0:8000

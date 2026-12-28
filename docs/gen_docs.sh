#!/bin/bash
#
# Generate ProperDocs markdown from documented Quadrate module files.
#
# Parses /// doc comments with @param, @return, @example, @error, @field tags
# and generates structured markdown documentation.
#
# Also generates the language reference from lib/qc/include/quadrate/qc/reference.def.
#
# Usage:
#     ./docs/gen_docs.sh                           # Generate all docs
#     ./docs/gen_docs.sh stdlib/math/qd/math/math.qd  # Single file
#

set -euo pipefail

# Field separator for the packed records below. A doc comment can contain any printable
# character -- math::abs documents its return as `|x|` -- so the separator must be one that
# cannot: ASCII unit separator.
SEP=$'\x1f'
# Between the entries of a list packed in one field (parameters, returns, errors, examples),
# whose text may contain ';' itself: record separator.
EXSEP=$'\x1e'

# A type as a doc tag writes it. This used to be `[a-zA-Z0-9_]+`, which matched a bare `i64`
# and nothing else: `@return args []str Array of argument strings` matched no branch at all,
# so the row vanished from the table and the text landed in the prose, and `@param f
# fn(i64 -- i64) ...` kept `fn` as the type and pushed the signature into the description.
# The forms here are the ones a tag can carry without a ':' in them -- `[]str`, `[][]i64`,
# `?Node`, `Box<i64>`, `fn(i64 -- i64)`. A qualified `mod::Point` is deliberately not among
# them: the records below are packed with ':' between the fields, so one would split wrong.
DOC_TYPE_RE='((\[\])*\??(fn\([^)]*\)|[a-zA-Z_][a-zA-Z0-9_]*(<[^>]*>)?))'

# A pipe inside a table cell ends the cell, so a description that contains one -- math::abs
# documents its return as `|x|` -- has to be escaped where it lands in a table.
md_cell() {
    printf '%s' "${1//|/\\|}"
}

# Sort records by name, ignoring case. Plain `sort` follows the caller's locale, so the same
# source gave pages in a different order on every machine.
sort_names() {
    LC_ALL=C sort -f
}

# Find project root (parent of docs directory)
SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
PROJECT_ROOT="$(dirname "$SCRIPT_DIR")"

# Output directories
DOCS_DIR="$PROJECT_ROOT/docs/docs/stdlib"
JSON_DIR="$PROJECT_ROOT/docs/api"

# Standard library modules (core modules only - external packages are not included)
declare -A STDLIB_MODULES=(
    ["bits"]="stdlib/bits/qd/bits/bits.qd"
    ["bytes"]="stdlib/bytes/qd/bytes/bytes.qd"
    ["flag"]="stdlib/flag/qd/flag/flag.qd"
    ["decimal"]="stdlib/decimal/qd/decimal/decimal.qd"
    ["fmt"]="stdlib/fmt/qd/fmt/fmt.qd"
    ["io"]="stdlib/io/qd/io/io.qd"
    ["limits"]="stdlib/limits/qd/limits/limits.qd"
    ["math"]="stdlib/math/qd/math/math.qd"
    ["mem"]="stdlib/mem/qd/mem/mem.qd"
    ["os"]="stdlib/os/qd/os/os.qd"
    ["path"]="stdlib/path/qd/path/path.qd"
    ["rand"]="stdlib/rand/qd/rand/rand.qd"
    ["sb"]="stdlib/sb/qd/sb/sb.qd"
    ["signal"]="stdlib/signal/qd/signal/signal.qd"
    ["strings"]="stdlib/strings/qd/strings/strings.qd"
    ["strconv"]="stdlib/strconv/qd/strconv/strconv.qd"
    ["term"]="stdlib/term/qd/term/term.qd"
    ["testing"]="stdlib/testing/qd/testing/testing.qd"
    ["thread"]="stdlib/thread/qd/thread/thread.qd"
    ["time"]="stdlib/time/qd/time/time.qd"
    ["unicode"]="stdlib/unicode/qd/unicode/unicode.qd"
    ["crypto"]="stdlib/crypto/qd/crypto/crypto.qd"
    ["json"]="stdlib/json/qd/json/json.qd"
    ["http"]="stdlib/http/qd/http/http.qd"
    ["tls"]="stdlib/tls/qd/tls/tls.qd"
    ["regex"]="stdlib/regex/qd/regex/regex.qd"
    ["log"]="stdlib/log/qd/log/log.qd"
    ["base64"]="stdlib/base64/qd/base64/base64.qd"
    ["uri"]="stdlib/uri/qd/uri/uri.qd"
    ["uuid"]="stdlib/uuid/qd/uuid/uuid.qd"
    ["hex"]="stdlib/hex/qd/hex/hex.qd"
    ["fuzzy"]="stdlib/fuzzy/qd/fuzzy/fuzzy.qd"
    ["ct"]="stdlib/ct/qd/ct/ct.qd"
    ["hof"]="stdlib/hof/qd/hof/hof.qd"
    ["sort"]="stdlib/sort/qd/sort/sort.qd"
    ["net"]="stdlib/net/qd/net/net.qd"
    ["tty"]="stdlib/tty/qd/tty/tty.qd"
    ["error"]="stdlib/error/qd/error/error.qd"
)

# Get module name from file path
get_module_name() {
    local filepath="$1"
    # Extract module name from path like stdlib/math/qd/math/math.qd -> math
    # or stdlib/math/qd/math/module.qd -> math (backwards compat)
    local name
    name=$(echo "$filepath" | sed -n 's|.*/qd/\([^/]*\)/[^/]*\.qd|\1|p')
    echo "$name"
}

# Escape special characters for JSON
json_escape() {
    local s="$1"
    s="${s//\\/\\\\}"
    s="${s//\"/\\\"}"
    s="${s//$'\n'/\\n}"
    s="${s//$'\t'/\\t}"
    echo "$s"
}

# Expand use *.qd includes and concatenate all content
expand_includes() {
    local filepath="$1"
    local dir
    dir=$(dirname "$filepath")

    while IFS= read -r line || [[ -n "$line" ]]; do
        local trimmed="${line#"${line%%[![:space:]]*}"}"
        trimmed="${trimmed%"${trimmed##*[![:space:]]}"}"

        # Handle use *.qd includes
        if [[ "$trimmed" =~ ^use[[:space:]]+([a-zA-Z0-9_]+\.qd) ]]; then
            local include_file="$dir/${BASH_REMATCH[1]}"
            if [[ -f "$include_file" ]]; then
                expand_includes "$include_file"
            fi
        else
            echo "$line"
        fi
    done < "$filepath"
}

# Parse a single module file and generate markdown + JSON
parse_module() {
    local filepath="$1"
    local module_name
    module_name=$(get_module_name "$filepath")

    if [[ -z "$module_name" ]]; then
        module_name=$(basename "$filepath" .qd)
    fi

    # Arrays to hold parsed items
    local -a module_desc=()
    local -a constants=()      # "name|value|description"
    local -a structs=()        # "name|description|field1:type1:desc1,field2:type2:desc2"
    local -a functions=()      # "name|signature|failable|description|params|returns|errors|examples"

    # Current doc buffer
    local -a doc_buffer=()
    local module_doc_found=0
    local in_struct=0
    local struct_name=""
    local struct_desc=""
    local struct_fields=""
    local struct_doc_fields=""

    # Expand includes and parse the combined content
    while IFS= read -r line || [[ -n "$line" ]]; do
        local trimmed="${line#"${line%%[![:space:]]*}"}"
        trimmed="${trimmed%"${trimmed##*[![:space:]]}"}"

        # Collect doc comments
        if [[ "$trimmed" =~ ^/// ]]; then
            local doc_text="${trimmed#///}"
            doc_text="${doc_text# }"
            doc_buffer+=("$doc_text")
            continue
        fi

        # Skip regular comments
        if [[ "$trimmed" =~ ^// ]] || [[ "$trimmed" =~ ^/\* ]]; then
            continue
        fi

        # Skip empty lines but check for module doc
        if [[ -z "$trimmed" ]]; then
            if [[ ${#doc_buffer[@]} -gt 0 && $module_doc_found -eq 0 && ${#module_desc[@]} -eq 0 ]]; then
                module_desc=("${doc_buffer[@]}")
                module_doc_found=1
                doc_buffer=()
            fi
            continue
        fi

        # Check if public
        local is_public=0
        if [[ "$trimmed" =~ ^pub[[:space:]] ]]; then
            is_public=1
        fi

        # Parse function (including method syntax)
        # The parameter list may contain one level of nested parentheses -- a function-pointer
        # type such as `pred:fn(T -- i64)`. A plain `[^)]*` stops at that inner `)`, which
        # published every such signature truncated mid-type, with the return section missing and
        # the parenthesis unbalanced: `(arr:[]T pred:fn(T -- i64)`. Match non-paren runs and
        # balanced one-level groups instead. Group 5 is the repeat, so `!` moved to group 6.
        # `fn` or `def`: a `def` binds its inputs, which is the body's business, not the caller's
        local fn_regex='(fn|def)[[:space:]]+(\([^)]*\)[[:space:]]+)?([a-zA-Z_][a-zA-Z0-9_]*)(<[^>]*>)?[[:space:]]*\(([^()]*(\([^()]*\)[^()]*)*)\)[[:space:]]*(!?)'
        if [[ "$trimmed" =~ $fn_regex ]]; then
            local fn_receiver="${BASH_REMATCH[2]}"
            local fn_name="${BASH_REMATCH[3]}"
            local fn_type_params="${BASH_REMATCH[4]}"
            local fn_sig="${BASH_REMATCH[5]}"
            local fn_failable="${BASH_REMATCH[7]}"

            if [[ $is_public -eq 1 ]]; then
                # Parse doc comment
                local desc="" params="" returns="" errors="" examples=""
                for doc_line in "${doc_buffer[@]}"; do
                    # A doccheck: line is for tools/check_docs.py, which reads it from the source
                    [[ "$doc_line" =~ ^doccheck: ]] && continue
                    if [[ "$doc_line" =~ ^@param[[:space:]]+([a-zA-Z_][a-zA-Z0-9_]*)[[:space:]]+${DOC_TYPE_RE}[[:space:]]*(.*) ]]; then
                        local p_name="${BASH_REMATCH[1]}"
                        local p_type="${BASH_REMATCH[2]}"
                        local p_desc="${BASH_REMATCH[6]}"
                        params+="${p_name}:${p_type}:${p_desc}$EXSEP"
                    elif [[ "$doc_line" =~ ^@return[[:space:]]+([a-zA-Z_][a-zA-Z0-9_]*)[[:space:]]+${DOC_TYPE_RE}[[:space:]]*(.*) ]]; then
                        local r_name="${BASH_REMATCH[1]}"
                        local r_type="${BASH_REMATCH[2]}"
                        local r_desc="${BASH_REMATCH[6]}"
                        returns+="${r_name}:${r_type}:${r_desc}$EXSEP"
                    elif [[ "$doc_line" =~ ^@example[[:space:]]+(.*) ]]; then
                        examples+="${BASH_REMATCH[1]}$EXSEP"
                    elif [[ "$doc_line" =~ ^@error[[:space:]]+(Err[a-zA-Z0-9_]+)[[:space:]]+(.*) ]]; then
                        local e_code="${BASH_REMATCH[1]}"
                        local e_desc="${BASH_REMATCH[2]}"
                        errors+="${e_code}:${e_desc}$EXSEP"
                    elif [[ "$doc_line" =~ ^@error[[:space:]]+(.*) ]]; then
                        errors+=":${BASH_REMATCH[1]}$EXSEP"
                    elif [[ ! "$doc_line" =~ ^@ ]]; then
                        if [[ -n "$desc" ]]; then
                            desc+=" "
                        fi
                        desc+="$doc_line"
                    fi
                done

                local sig_str
                if [[ -n "$fn_sig" ]]; then
                    sig_str="($fn_sig)"
                else
                    sig_str="()"
                fi

                # For methods, prepend receiver to signature display
                if [[ -n "$fn_receiver" ]]; then
                    fn_receiver="${fn_receiver%% }"
                    sig_str="$fn_receiver $fn_name${fn_type_params}$sig_str"
                fi

                functions+=("$fn_name$SEP$sig_str$SEP$fn_failable$SEP$desc$SEP$params$SEP$returns$SEP$errors$SEP$examples")
            fi
            doc_buffer=()

        # Parse constant
        elif [[ "$trimmed" =~ const[[:space:]]+([a-zA-Z_][a-zA-Z0-9_]*)[[:space:]]*=[[:space:]]*(.+) ]]; then
            local const_name="${BASH_REMATCH[1]}"
            local const_value="${BASH_REMATCH[2]}"

            if [[ $is_public -eq 1 ]]; then
                local desc=""
                for doc_line in "${doc_buffer[@]}"; do
                    # A doccheck: line is for tools/check_docs.py, which reads it from the source
                    [[ "$doc_line" =~ ^doccheck: ]] && continue
                    if [[ ! "$doc_line" =~ ^@ ]]; then
                        if [[ -n "$desc" ]]; then
                            desc+=" "
                        fi
                        desc+="$doc_line"
                    fi
                done
                constants+=("$const_name$SEP$const_value$SEP$desc")
            fi
            doc_buffer=()

        # Parse struct
        elif [[ "$trimmed" =~ struct[[:space:]]+([a-zA-Z_][a-zA-Z0-9_]*) ]]; then
            struct_name="${BASH_REMATCH[1]}"

            if [[ $is_public -eq 1 ]]; then
                struct_desc=""
                struct_doc_fields=""
                for doc_line in "${doc_buffer[@]}"; do
                    # A doccheck: line is for tools/check_docs.py, which reads it from the source
                    [[ "$doc_line" =~ ^doccheck: ]] && continue
                    if [[ "$doc_line" =~ ^@field[[:space:]]+([a-zA-Z_][a-zA-Z0-9_]*)[[:space:]]+${DOC_TYPE_RE}[[:space:]]*(.*) ]]; then
                        local f_name="${BASH_REMATCH[1]}"
                        local f_type="${BASH_REMATCH[2]}"
                        local f_desc="${BASH_REMATCH[6]}"
                        struct_doc_fields+="${f_name}~${f_type}~${f_desc}§"
                    elif [[ ! "$doc_line" =~ ^@ ]]; then
                        if [[ -n "$struct_desc" ]]; then
                            struct_desc+=" "
                        fi
                        struct_desc+="$doc_line"
                    fi
                done

                if [[ -n "$struct_doc_fields" ]]; then
                    structs+=("$struct_name$SEP$struct_desc$SEP$struct_doc_fields")
                else
                    in_struct=1
                    struct_fields=""
                fi
            fi
            doc_buffer=()

        # Parse struct fields (if in struct body and no @field docs)
        elif [[ $in_struct -eq 1 ]]; then
            if [[ "$trimmed" == "}" ]]; then
                structs+=("$struct_name$SEP$struct_desc$SEP$struct_fields")
                in_struct=0
            elif [[ "$trimmed" =~ ^([a-zA-Z_][a-zA-Z0-9_]*)[[:space:]]*:[[:space:]]*([a-zA-Z0-9_]+) ]]; then
                local f_name="${BASH_REMATCH[1]}"
                local f_type="${BASH_REMATCH[2]}"
                struct_fields+="${f_name}~${f_type}~§"
            fi

        # Import/use statement - module doc comes before this
        elif [[ "$trimmed" =~ ^import[[:space:]] ]] || [[ "$trimmed" =~ ^use[[:space:]] ]]; then
            if [[ ${#doc_buffer[@]} -gt 0 && ${#module_desc[@]} -eq 0 ]]; then
                module_desc=("${doc_buffer[@]}")
                module_doc_found=1
            fi
            doc_buffer=()

        else
            doc_buffer=()
        fi

    done < <(expand_includes "$filepath")

    # Generate markdown
    generate_markdown "$module_name" module_desc constants structs functions "$filepath"

    # Generate JSON
    generate_json "$module_name" module_desc constants structs functions
}

# Helper to extract receiver type from signature like "(v:Vec2) name(...)"
get_receiver_type() {
    local sig="$1"
    # Match pattern like "(v:Vec2) name" - extract Vec2
    # Only match if the first part is a valid identifier (no spaces or --)
    # A generic receiver `(v:Vec<T>)` names the struct `Vec`: without the `<...>` here every ct
    # method fell through to the flat function list, away from its struct.
    local pattern='^\(([a-zA-Z_][a-zA-Z0-9_]*):([A-Za-z][a-zA-Z0-9_]*)(<[^>]*>)?\)'
    if [[ "$sig" =~ $pattern ]]; then
        echo "${BASH_REMATCH[2]}"
    fi
}

# Helper to output a single function's documentation
output_function() {
    local module_name="$1"
    local func="$2"
    local heading_level="$3"  # "###" or "####"
    local output=""

    IFS=$'\x1f' read -r f_name f_sig f_failable f_desc f_params f_returns f_errors f_examples <<< "$func"

    output+="$heading_level \`fn\` $f_name"$'\n\n'

    # Description
    if [[ -n "$f_desc" ]]; then
        output+="$f_desc"$'\n\n'
    fi

    # Signature
    output+="**Signature:** \`$f_sig$f_failable\`"$'\n\n'

    # Parameters table
    if [[ -n "$f_params" ]]; then
        output+="| Parameter | Type | Description |"$'\n'
        output+="|-----------|------|-------------|"$'\n'
        IFS="$EXSEP" read -ra param_arr <<< "$f_params"
        for param in "${param_arr[@]}"; do
            [[ -z "$param" ]] && continue
            IFS=':' read -r p_name p_type p_desc <<< "$param"
            output+="| \`$p_name\` | \`$p_type\` | $(md_cell "$p_desc") |"$'\n'
        done
        output+=$'\n'
    fi

    # Returns table
    if [[ -n "$f_returns" ]]; then
        output+="| Output | Type | Description |"$'\n'
        output+="|--------|------|-------------|"$'\n'
        IFS="$EXSEP" read -ra return_arr <<< "$f_returns"
        for ret in "${return_arr[@]}"; do
            [[ -z "$ret" ]] && continue
            IFS=':' read -r r_name r_type r_desc <<< "$ret"
            output+="| \`$r_name\` | \`$r_type\` | $(md_cell "$r_desc") |"$'\n'
        done
        output+=$'\n'
    fi

    # Errors table
    if [[ -n "$f_errors" ]]; then
        output+="| Error | Description |"$'\n'
        output+="|-------|-------------|"$'\n'
        IFS="$EXSEP" read -ra error_arr <<< "$f_errors"
        for err in "${error_arr[@]}"; do
            [[ -z "$err" ]] && continue
            IFS=':' read -r e_code e_desc <<< "$err"
            if [[ -n "$e_code" ]]; then
                output+="| \`$module_name::$e_code\` | $(md_cell "$e_desc") |"$'\n'
            else
                output+="| - | $(md_cell "$e_desc") |"$'\n'
            fi
        done
        output+=$'\n'
    fi

    # Examples
    if [[ -n "$f_examples" ]]; then
        output+="**Example:**"$'\n\n'
        output+="\`\`\`qd"$'\n'
        IFS="$EXSEP" read -ra example_arr <<< "$f_examples"
        for ex in "${example_arr[@]}"; do
            [[ -z "$ex" ]] && continue
            # Transform "code -> output" format. The trailing `-> name` (or `-> name name`,
            # for a word that returns two values) is the result annotation and becomes a
            # comment. Anything else after the last arrow is code: io::readline's example binds
            # two values inside a switch arm and goes on using them, and rewriting that as a
            # comment swallowed the rest of the line and left the block unparseable.
            _tok='([A-Za-z_][A-Za-z0-9_]*|-?[0-9][0-9._]*|"[^"]*")'
            if [[ "$ex" =~ ^(.+)[[:space:]]-\>[[:space:]](${_tok}([[:space:]]+${_tok})*)$ ]]; then
                output+="${BASH_REMATCH[1]}  // ${BASH_REMATCH[2]}"$'\n'
            else
                output+="$ex"$'\n'
            fi
        done
        output+="\`\`\`"$'\n'
    fi

    echo -n "$output"
}

# Generate markdown documentation
generate_markdown() {
    local module_name="$1"
    local -n _module_desc=$2
    local -n _constants=$3
    local -n _structs=$4
    local -n _functions=$5
    local module_file="$6"

    local output=""

    # Title with `use` prefix
    output+="# \`use\` $module_name"$'\n\n'

    # Every example on this page comes from an `@example` line in the module's source, so it is
    # a fragment that only makes sense against that module. The marker below tells
    # tools/check_docs.py what to compile them with; without it the whole page goes unchecked.
    #
    # It is opt-in per module, declared by a `/// doccheck: page-context` line in the module's
    # own doc comment, because turning it on means every `@example` in that module has to be a
    # fragment that compiles on its own. Several modules write theirs against named values the
    # prose supplies (`buf 0 10 0x41 bytes::contains`), and those have to be made self-contained
    # before the page can be checked.
    # A module may name extra context its examples need, by writing it after the marker:
    # `/// doccheck: page-context use mem`.
    # `|| true`: this script runs under `set -e` with `pipefail`, and grep exits non-zero for
    # every module that has not opted in -- which killed the run at the third module.
    if grep -q "doccheck: page-context" "$module_file" 2>/dev/null; then
        output+="<!-- doccheck: page-context use $module_name -->"$'\n\n'
        # Anything the module named after the marker: another `use`, or a declaration its
        # examples call (`fn worker() { }`), since the preamble lands outside `fn main`.
        while IFS= read -r ctx_line; do
            [[ -z "$ctx_line" ]] && continue
            output+="<!-- doccheck: page-context $ctx_line -->"$'\n\n'
        done < <(grep "doccheck: page-context" "$module_file" 2>/dev/null \
            | sed 's/.*doccheck: page-context[[:space:]]*//' || true)
        # Values the module's examples are written against, one per `/// doccheck: page-setup`
        # line in its doc comment.
        while IFS= read -r setup_line; do
            [[ -z "$setup_line" ]] && continue
            output+="<!-- doccheck: page-setup $setup_line -->"$'\n\n'
        done < <(grep "doccheck: page-setup" "$module_file" 2>/dev/null \
            | sed 's/.*doccheck: page-setup[[:space:]]*//' || true)
    fi

    # Module description (with example block detection)
    #
    # A `doccheck:` line in the module's doc comment is emitted as an HTML comment just above the
    # fence, which is where tools/check_docs.py looks for it. It has to come from the source:
    # signal.md carried a hand-added `<!-- doccheck: compile-only -->` that every regeneration of
    # this file silently dropped, because nothing here knew the marker existed.
    local in_example=0
    local pending_doccheck=""
    for desc in "${_module_desc[@]}"; do
        if [[ "$desc" =~ ^doccheck:[[:space:]]*(.*) ]]; then
            pending_doccheck="${BASH_REMATCH[1]}"
        elif [[ "$desc" =~ ^Example: ]]; then
            output+="**Example:**"$'\n\n'
            # check_docs.py only sees the marker on the line directly above the fence
            if [[ -n "$pending_doccheck" ]]; then
                output+="<!-- doccheck: $pending_doccheck -->"$'\n'
                pending_doccheck=""
            fi
            output+="\`\`\`qd"$'\n'
            in_example=1
        elif [[ $in_example -eq 1 ]]; then
            # Check if still in indented example code
            if [[ "$desc" =~ ^[[:space:]] ]] || [[ -z "$desc" ]]; then
                # Remove leading indentation (2 spaces) from example lines
                local unindented="${desc#  }"
                output+="$unindented"$'\n'
            else
                # End of example block
                output+="\`\`\`"$'\n\n'
                in_example=0
                output+="$desc"$'\n'
            fi
        else
            output+="$desc"$'\n'
        fi
    done
    # Close example block if still open at end
    if [[ $in_example -eq 1 ]]; then
        output+="\`\`\`"$'\n'
    fi
    if [[ ${#_module_desc[@]} -gt 0 ]]; then
        output+=$'\n'
    fi

    # Sort constants by name
    IFS=$'\n' sorted_constants=($(sort_names <<<"${_constants[*]}")); unset IFS

    # Constants table
    if [[ ${#sorted_constants[@]} -gt 0 && -n "${sorted_constants[0]}" ]]; then
        output+="## Constants"$'\n\n'
        output+="| Name | Value | Description |"$'\n'
        output+="|------|-------|-------------|"$'\n'
        for const in "${sorted_constants[@]}"; do
            [[ -z "$const" ]] && continue
            IFS=$'\x1f' read -r c_name c_value c_desc <<< "$const"
            output+="| \`$c_name\` | \`$c_value\` | $(md_cell "$c_desc") |"$'\n'
        done
        output+=$'\n'
    fi

    # Sort functions and structs
    IFS=$'\n' sorted_functions=($(sort_names <<<"${_functions[*]}")); unset IFS
    IFS=$'\n' sorted_structs=($(sort_names <<<"${_structs[*]}")); unset IFS

    # Collect struct names for grouping
    declare -A struct_names
    for struct in "${sorted_structs[@]}"; do
        [[ -z "$struct" ]] && continue
        IFS=$'\x1f' read -r s_name s_desc s_fields <<< "$struct"
        struct_names["$s_name"]=1
    done

    # Separate functions into:
    # - standalone (no receiver, doesn't construct a struct)
    # - constructors (no receiver, returns a struct type)
    # - methods (has receiver matching a struct)
    local -a standalone_funcs=()
    declare -A struct_methods      # struct_name -> list of method functions
    declare -A struct_constructors # struct_name -> list of constructor functions

    for func in "${sorted_functions[@]}"; do
        [[ -z "$func" ]] && continue
        IFS=$'\x1f' read -r f_name f_sig f_failable f_desc f_params f_returns f_errors f_examples <<< "$func"

        local receiver_type
        receiver_type=$(get_receiver_type "$f_sig")

        if [[ -n "$receiver_type" ]] && [[ -v "struct_names[$receiver_type]" ]]; then
            # Method on a struct (has receiver)
            struct_methods["$receiver_type"]+="$func"$'\n'
        else
            # Check if this is a constructor (returns a struct type)
            local is_constructor=0
            for s_name in "${!struct_names[@]}"; do
                # Match function name pattern like vec2_zero, mat4_identity
                local s_lower="${s_name,,}"
                if [[ "$f_name" =~ ^${s_lower}_ ]] || [[ "$f_returns" == *":$s_name:"* ]]; then
                    struct_constructors["$s_name"]+="$func"$'\n'
                    is_constructor=1
                    break
                fi
            done
            if [[ $is_constructor -eq 0 ]]; then
                standalone_funcs+=("$func")
            fi
        fi
    done

    # Output standalone functions first (functions that don't belong to any struct)
    if [[ ${#standalone_funcs[@]} -gt 0 && -n "${standalone_funcs[0]}" ]]; then
        output+="## Functions"$'\n\n'
        local first=1
        for func in "${standalone_funcs[@]}"; do
            [[ -z "$func" ]] && continue
            if [[ $first -eq 0 ]]; then
                output+=$'\n'"---"$'\n\n'
            fi
            first=0
            output+="$(output_function "$module_name" "$func" "###")"$'\n'
        done
    fi

    # Output each struct with its constructors and methods
    for struct in "${sorted_structs[@]}"; do
        [[ -z "$struct" ]] && continue
        IFS=$'\x1f' read -r s_name s_desc s_fields <<< "$struct"

        output+="## $s_name"$'\n\n'

        if [[ -n "$s_desc" ]]; then
            output+="$s_desc"$'\n\n'
        fi

        # Fields table
        output+="### Struct"$'\n\n'
        if [[ -n "$s_fields" ]]; then
            output+="| Field | Type | Description |"$'\n'
            output+="|-------|------|-------------|"$'\n'
            IFS='§' read -ra field_arr <<< "$s_fields"
            for field in "${field_arr[@]}"; do
                [[ -z "$field" ]] && continue
                IFS='~' read -r f_name f_type f_desc <<< "$field"
                output+="| \`$f_name\` | \`$f_type\` | $(md_cell "$f_desc") |"$'\n'
            done
            output+=$'\n'
        fi

        # Constructor functions for this struct
        local constructors=""
        if [[ -v "struct_constructors[$s_name]" ]]; then
            constructors="${struct_constructors[$s_name]}"
        fi
        if [[ -n "$constructors" ]]; then
            output+="### Constructors"$'\n\n'
            local first=1
            while IFS= read -r func; do
                [[ -z "$func" ]] && continue
                if [[ $first -eq 0 ]]; then
                    output+=$'\n'"---"$'\n\n'
                fi
                first=0
                output+="$(output_function "$module_name" "$func" "####")"$'\n'
            done <<< "$constructors"
            output+=$'\n'
        fi

        # Methods for this struct
        local methods=""
        if [[ -v "struct_methods[$s_name]" ]]; then
            methods="${struct_methods[$s_name]}"
        fi
        if [[ -n "$methods" ]]; then
            output+="### Methods"$'\n\n'
            local first=1
            while IFS= read -r func; do
                [[ -z "$func" ]] && continue
                if [[ $first -eq 0 ]]; then
                    output+=$'\n'"---"$'\n\n'
                fi
                first=0
                output+="$(output_function "$module_name" "$func" "####")"$'\n'
            done <<< "$methods"
            output+=$'\n'
        fi
    done

    # Write to file
    local md_path="$DOCS_DIR/$module_name.md"
    echo -n "$output" > "$md_path"
}

# Generate JSON documentation
generate_json() {
    local module_name="$1"
    local -n __module_desc=$2
    local -n __constants=$3
    local -n __structs=$4
    local -n __functions=$5

    local desc_joined=""
    for d in "${__module_desc[@]}"; do
        [[ "$d" =~ ^doccheck: ]] && continue
        if [[ -n "$desc_joined" ]]; then
            desc_joined+=" "
        fi
        desc_joined+="$d"
    done

    local output="{"$'\n'
    output+="  \"name\": \"$module_name\","$'\n'
    output+="  \"description\": \"$(json_escape "$desc_joined")\","$'\n'

    # Constants
    output+="  \"constants\": ["$'\n'
    local first=1
    IFS=$'\n' sorted_constants=($(sort_names <<<"${__constants[*]}")); unset IFS
    for const in "${sorted_constants[@]}"; do
        [[ -z "$const" ]] && continue
        IFS=$'\x1f' read -r c_name c_value c_desc <<< "$const"
        if [[ $first -eq 0 ]]; then
            output+=","$'\n'
        fi
        first=0
        output+="    {"$'\n'
        output+="      \"name\": \"$c_name\","$'\n'
        output+="      \"value\": \"$(json_escape "$c_value")\","$'\n'
        output+="      \"description\": \"$(json_escape "$c_desc")\""$'\n'
        output+="    }"
    done
    output+=$'\n  ],'$'\n'

    # Structs
    output+="  \"structs\": ["$'\n'
    first=1
    IFS=$'\n' sorted_structs=($(sort_names <<<"${__structs[*]}")); unset IFS
    for struct in "${sorted_structs[@]}"; do
        [[ -z "$struct" ]] && continue
        IFS=$'\x1f' read -r s_name s_desc s_fields <<< "$struct"
        if [[ $first -eq 0 ]]; then
            output+=","$'\n'
        fi
        first=0
        output+="    {"$'\n'
        output+="      \"name\": \"$s_name\","$'\n'
        output+="      \"description\": \"$(json_escape "$s_desc")\","$'\n'
        output+="      \"fields\": ["$'\n'
        local first_field=1
        IFS='§' read -ra field_arr <<< "$s_fields"
        for field in "${field_arr[@]}"; do
            [[ -z "$field" ]] && continue
            IFS='~' read -r f_name f_type f_desc <<< "$field"
            if [[ $first_field -eq 0 ]]; then
                output+=","$'\n'
            fi
            first_field=0
            output+="        {\"name\": \"$f_name\", \"type\": \"$f_type\", \"description\": \"$(json_escape "$f_desc")\"}"
        done
        output+=$'\n      ]'$'\n'
        output+="    }"
    done
    output+=$'\n  ],'$'\n'

    # Functions
    output+="  \"functions\": ["$'\n'
    first=1
    IFS=$'\n' sorted_functions=($(sort_names <<<"${__functions[*]}")); unset IFS
    for func in "${sorted_functions[@]}"; do
        [[ -z "$func" ]] && continue
        IFS=$'\x1f' read -r f_name f_sig f_failable f_desc f_params f_returns f_errors f_examples <<< "$func"
        if [[ $first -eq 0 ]]; then
            output+=","$'\n'
        fi
        first=0

        local failable_bool="false"
        [[ "$f_failable" == "!" ]] && failable_bool="true"

        output+="    {"$'\n'
        output+="      \"name\": \"$f_name\","$'\n'
        output+="      \"signature\": \"$(json_escape "$f_sig")\","$'\n'
        output+="      \"failable\": $failable_bool,"$'\n'
        output+="      \"description\": \"$(json_escape "$f_desc")\","$'\n'

        # Params
        output+="      \"params\": ["
        local first_p=1
        IFS="$EXSEP" read -ra param_arr <<< "$f_params"
        for param in "${param_arr[@]}"; do
            [[ -z "$param" ]] && continue
            IFS=':' read -r p_name p_type p_desc <<< "$param"
            if [[ $first_p -eq 0 ]]; then
                output+=", "
            fi
            first_p=0
            output+="{\"name\": \"$p_name\", \"type\": \"$p_type\", \"description\": \"$(json_escape "$p_desc")\"}"
        done
        output+="],"$'\n'

        # Returns
        output+="      \"returns\": ["
        local first_r=1
        IFS="$EXSEP" read -ra return_arr <<< "$f_returns"
        for ret in "${return_arr[@]}"; do
            [[ -z "$ret" ]] && continue
            IFS=':' read -r r_name r_type r_desc <<< "$ret"
            if [[ $first_r -eq 0 ]]; then
                output+=", "
            fi
            first_r=0
            output+="{\"name\": \"$r_name\", \"type\": \"$r_type\", \"description\": \"$(json_escape "$r_desc")\"}"
        done
        output+="],"$'\n'

        # Errors
        output+="      \"errors\": ["
        local first_e=1
        IFS="$EXSEP" read -ra error_arr <<< "$f_errors"
        for err in "${error_arr[@]}"; do
            [[ -z "$err" ]] && continue
            IFS=':' read -r e_code e_desc <<< "$err"
            if [[ $first_e -eq 0 ]]; then
                output+=", "
            fi
            first_e=0
            output+="{\"code\": \"$e_code\", \"description\": \"$(json_escape "$e_desc")\"}"
        done
        output+="],"$'\n'

        # Examples
        output+="      \"examples\": ["
        local first_ex=1
        IFS="$EXSEP" read -ra example_arr <<< "$f_examples"
        for ex in "${example_arr[@]}"; do
            [[ -z "$ex" ]] && continue
            if [[ $first_ex -eq 0 ]]; then
                output+=", "
            fi
            first_ex=0
            output+="\"$(json_escape "$ex")\""
        done
        output+="]"$'\n'
        output+="    }"
    done
    output+=$'\n  ]'$'\n'
    output+="}"$'\n'

    # Write to file
    local json_path="$JSON_DIR/$module_name.json"
    echo -n "$output" > "$json_path"
}

# Generate language reference from reference.def
generate_reference() {
    local ref_def="$PROJECT_ROOT/lib/qc/include/quadrate/qc/reference.def"

    if [[ ! -f "$ref_def" ]]; then
        echo "Warning: $ref_def not found, skipping reference generation"
        return
    fi

    echo "Generating language reference..."

    local -a keywords=()      # "name|description|examples|details"
    local -a builtins=()      # "name|signature|description|category|examples|details"
    local current_category=""
    local -a doc_buffer=()

    # A section is `// ====`, its name on the next line, then optional prose. Only that first
    # line names the category; every comment line used to, so the last line of a paragraph of
    # prose became the heading.
    local after_rule=0 named=0
    while IFS= read -r line || [[ -n "$line" ]]; do
        # Track category from section comments. The rule that closes a section's name line
        # does not open another.
        if [[ "$line" =~ ^//[[:space:]]*===.* ]]; then
            if (( named )); then
                named=0
            else
                after_rule=1
            fi
            continue
        fi
        named=0

        if [[ "$line" =~ ^///  ]]; then
            : # Skip doc comments here, handle below
        elif [[ "$line" =~ ^//[[:space:]]+([^=].*)$ ]]; then
            if (( ! after_rule )); then
                continue
            fi
            after_rule=0
            named=1
            current_category="${BASH_REMATCH[1]}"
            current_category="${current_category#"${current_category%%[![:space:]]*}"}"
            current_category="${current_category%"${current_category##*[![:space:]]}"}"
            continue
        fi

        # Collect doc comments
        if [[ "$line" =~ ^/// ]]; then
            local doc_text="${line#///}"
            doc_text="${doc_text# }"
            doc_buffer+=("$doc_text")
            continue
        fi

        # Parse KEYWORD(name, "description")
        if [[ "$line" =~ KEYWORD\(([^,]+),[[:space:]]*\"([^\"]*)\"\) ]]; then
            local kw_name="${BASH_REMATCH[1]}"
            local kw_desc="${BASH_REMATCH[2]}"

            local examples="" details=""
            for doc in "${doc_buffer[@]}"; do
                if [[ "$doc" =~ ^@example[[:space:]]+(.*) ]]; then
                    examples+="${BASH_REMATCH[1]}$EXSEP"
                elif [[ "$doc" =~ ^@detail([[:space:]](.*))?$ ]]; then
                    details+="${BASH_REMATCH[2]}$EXSEP"
                fi
            done

            keywords+=("$kw_name$SEP$kw_desc$SEP$examples$SEP$details")
            doc_buffer=()
            continue
        fi

        # Parse BUILTIN(name, "signature", "description")
        if [[ "$line" =~ BUILTIN\(([^,]+),[[:space:]]*\"([^\"]*)\"\,[[:space:]]*\"([^\"]*)\"\) ]]; then
            local bi_name="${BASH_REMATCH[1]}"
            local bi_sig="${BASH_REMATCH[2]}"
            local bi_desc="${BASH_REMATCH[3]}"

            local examples="" details=""
            for doc in "${doc_buffer[@]}"; do
                if [[ "$doc" =~ ^@example[[:space:]]+(.*) ]]; then
                    examples+="${BASH_REMATCH[1]}$EXSEP"
                elif [[ "$doc" =~ ^@detail([[:space:]](.*))?$ ]]; then
                    details+="${BASH_REMATCH[2]}$EXSEP"
                fi
            done

            builtins+=("$bi_name$SEP$bi_sig$SEP$bi_desc$SEP$current_category$SEP$examples$SEP$details")
            doc_buffer=()
            continue
        fi

        # Clear buffer on non-matching lines
        if [[ ! "$line" =~ ^// ]]; then
            doc_buffer=()
        fi

    done < "$ref_def"

    # Generate markdown
    local output=""
    output+="# Language Reference"$'\n\n'
    output+="This page documents all Quadrate keywords and built-in instructions."$'\n\n'

    # Keywords section
    if [[ ${#keywords[@]} -gt 0 ]]; then
        output+="## Keywords"$'\n\n'
        output+="| Keyword | Description |"$'\n'
        output+="|---------|-------------|"$'\n'
        for kw in "${keywords[@]}"; do
            IFS=$'\x1f' read -r kw_name kw_desc kw_examples kw_details <<< "$kw"
            local anchor="${kw_name//->/arrow}"
            anchor="${anchor//=>/case-arrow}"
            output+="| [\`$kw_name\`](#$anchor) | $kw_desc |"$'\n'
        done
        output+=$'\n'

        for kw in "${keywords[@]}"; do
            IFS=$'\x1f' read -r kw_name kw_desc kw_examples kw_details <<< "$kw"
            output+="### $kw_name"$'\n\n'
            output+="$kw_desc"$'\n\n'
            if [[ -n "$kw_examples" ]]; then
                output+="**Example:**"$'\n\n'
                output+="\`\`\`qd"$'\n'
                IFS="$EXSEP" read -ra ex_arr <<< "$kw_examples"
                for ex in "${ex_arr[@]}"; do
                    [[ -z "$ex" ]] && continue
                    output+="$ex"$'\n'
                done
                output+="\`\`\`"$'\n\n'
            fi
            [[ -n "$kw_details" ]] && output+="${kw_details//$EXSEP/$'\n'}"$'\n'
            output+=$'\n'"---"$'\n\n'
        done
    fi

    # Builtins by category
    output+="## Built-in Instructions"$'\n\n'

    declare -A categories
    for bi in "${builtins[@]}"; do
        IFS=$'\x1f' read -r bi_name bi_sig bi_desc bi_cat bi_examples bi_details <<< "$bi"
        [[ -z "$bi_cat" ]] && bi_cat="Other"
        categories["$bi_cat"]+="$bi"$'\n'
    done

    for cat in "${!categories[@]}"; do
        output+="### $cat"$'\n\n'
        output+="| Instruction | Signature | Description |"$'\n'
        output+="|-------------|-----------|-------------|"$'\n'

        while IFS= read -r bi; do
            [[ -z "$bi" ]] && continue
            IFS=$'\x1f' read -r bi_name bi_sig bi_desc bi_cat bi_examples bi_details <<< "$bi"
            local sig_display="-"
            [[ -n "$bi_sig" ]] && sig_display="\`$bi_sig\`"
            local anchor="${bi_name//+/plus}"
            anchor="${anchor//-/minus}"
            anchor="${anchor//\*/star}"
            anchor="${anchor//\//slash}"
            anchor="${anchor//%/percent}"
            anchor="${anchor//!/bang}"
            anchor="${anchor//</lt}"
            anchor="${anchor//>/gt}"
            anchor="${anchor//=/eq}"
            output+="| [\`$bi_name\`](#$anchor) | $sig_display | $bi_desc |"$'\n'
        done <<< "${categories[$cat]}"
        output+=$'\n'

        while IFS= read -r bi; do
            [[ -z "$bi" ]] && continue
            IFS=$'\x1f' read -r bi_name bi_sig bi_desc bi_cat bi_examples bi_details <<< "$bi"
            output+="#### $bi_name"$'\n\n'
            output+="$bi_desc"$'\n\n'
            if [[ -n "$bi_sig" ]]; then
                output+="**Signature:** \`$bi_sig\`"$'\n\n'
            fi
            if [[ -n "$bi_examples" ]]; then
                output+="**Example:**"$'\n\n'
                output+="\`\`\`qd"$'\n'
                IFS="$EXSEP" read -ra ex_arr <<< "$bi_examples"
                for ex in "${ex_arr[@]}"; do
                    [[ -z "$ex" ]] && continue
                    output+="$ex"$'\n'
                done
                output+="\`\`\`"$'\n\n'
            fi
            [[ -n "$bi_details" ]] && output+="${bi_details//$EXSEP/$'\n'}"$'\n'
            output+=$'\n'"---"$'\n\n'
        done <<< "${categories[$cat]}"
    done

    # Write reference
    local ref_path="$PROJECT_ROOT/docs/docs/reference.md"
    echo -n "$output" > "$ref_path"

    echo "  ${#keywords[@]} keywords, ${#builtins[@]} built-in instructions"
    echo "  Written to: $ref_path"
}

# Generate index page
generate_index() {
    local index_path="$DOCS_DIR/index.md"

    cat > "$index_path" << 'EOF'
# Standard Library

The Quadrate standard library provides modules for common programming tasks.

## Using Modules

Import a module with `use`:

```qd
use strings
use math

fn main() {
	"hello" strings::upper print nl  // "HELLO"
	16.0 math::sqrt print nl  // 4
}
```

## Fallible Functions

Functions marked with `!` can fail and require error handling:

```qd
use strings

fn main() {
	"hello" 0 3 strings::substring! print nl  // "hel"
}
```

## Available Modules

EOF

    echo "| Module | Description |" >> "$index_path"
    echo "|--------|-------------|" >> "$index_path"

    for name in $(echo "${!STDLIB_MODULES[@]}" | tr ' ' '\n' | sort_names); do
        local path="${STDLIB_MODULES[$name]}"
        local filepath="$PROJECT_ROOT/$path"
        if [[ -f "$filepath" ]]; then
            # Get first line of module description
            local desc=""
            while IFS= read -r line; do
                if [[ "$line" =~ ^///[[:space:]]*doccheck: ]]; then
                    continue
                fi
                if [[ "$line" =~ ^///[[:space:]]*(.*) ]]; then
                    desc="${BASH_REMATCH[1]}"
                    break
                fi
            done < "$filepath"

            # Truncate if too long
            if [[ ${#desc} -gt 60 ]]; then
                desc="${desc:0:60}..."
            fi

            echo "| [$name]($name.md) | $desc |" >> "$index_path"
        fi
    done
}

# Main
main() {
    if [[ $# -gt 0 ]]; then
        # Single file mode
        local filepath="$1"
        parse_module "$filepath"
        echo "Generated documentation for $(get_module_name "$filepath")"
    else
        # Generate all stdlib docs
        mkdir -p "$DOCS_DIR"
        mkdir -p "$JSON_DIR"

        echo "Generating documentation to $DOCS_DIR"

        local fn_total=0
        local const_total=0

        for name in $(echo "${!STDLIB_MODULES[@]}" | tr ' ' '\n' | sort_names); do
            local path="${STDLIB_MODULES[$name]}"
            local filepath="$PROJECT_ROOT/$path"

            if [[ ! -f "$filepath" ]]; then
                echo "  SKIP $name: $path not found"
                continue
            fi

            parse_module "$filepath"

            # Count items (rough count from generated files)
            local fn_count
            fn_count=$(grep -c "^### \`fn\`" "$DOCS_DIR/$name.md" 2>/dev/null) || fn_count=0
            # Count constants - lines between "## Constants" and next "##" that start with "| `"
            local const_count
            const_count=$(sed -n '/^## Constants$/,/^## /{ /^| `[A-Z]/p; }' "$DOCS_DIR/$name.md" 2>/dev/null | wc -l)
            const_count=${const_count// /}

            echo "  $name: $fn_count functions, $const_count constants"
        done

        # Generate index
        generate_index

        # Generate reference
        generate_reference

        echo ""
        echo "Generated ${#STDLIB_MODULES[@]} module docs + index"
        echo "Markdown: $DOCS_DIR"
        echo "JSON API: $JSON_DIR"
    fi
}

main "$@"

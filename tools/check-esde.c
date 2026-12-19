/* SPDX-License-Identifier: Apache-2.0 */
/* Check the authored ES-DE custom-systems file without a new dependency.

   The file is small and hand-authored, so this is a strict subset parser:
   elements, attributes and text, no doctype, entities or CDATA. It rejects
   anything it does not understand rather than guessing. */
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

enum {
    MAX_FILE = 65536,
    MAX_DEPTH = 8,
    MAX_NAME = 24,
    MAX_VALUE = 512,
    MAX_COMMANDS = 8
};

typedef struct {
    char name[MAX_NAME];
    size_t text_at;
} frame;

typedef struct {
    char label[MAX_VALUE];
    char text[MAX_VALUE];
} command;

static char document[MAX_FILE + 1];
static size_t document_length;

static bool starts_at(size_t at, const char *literal)
{
    const size_t length = strlen(literal);
    if (at + length > document_length)
        return false;
    return memcmp(document + at, literal, length) == 0;
}

static size_t find_from(size_t at, const char *literal)
{
    const size_t length = strlen(literal);
    for (size_t i = at; i + length <= document_length; ++i)
        if (memcmp(document + i, literal, length) == 0)
            return i;
    return document_length;
}

static bool name_char(char value)
{
    return (value >= 'A' && value <= 'Z') || (value >= 'a' && value <= 'z') ||
           (value >= '0' && value <= '9') || value == '_' || value == '-' ||
           value == '.' || value == ':';
}

static bool space_char(char value)
{
    return value == ' ' || value == '\t' || value == '\r' || value == '\n';
}

static bool copy_value(char destination[static MAX_VALUE], size_t from, size_t to)
{
    while (from < to && space_char(document[from]))
        ++from;
    while (to > from && space_char(document[to - 1]))
        --to;
    const size_t length = to - from;
    if (length == 0 || length >= MAX_VALUE)
        return false;
    memcpy(destination, document + from, length);
    destination[length] = '\0';
    return true;
}

static bool equals(const char value[static MAX_VALUE], const char *expected)
{
    return strcmp(value, expected) == 0;
}

static bool contains(const char value[static MAX_VALUE], const char *needle)
{
    return strstr(value, needle) != NULL;
}

static bool has_extension(const char value[static MAX_VALUE], const char *wanted)
{
    const size_t wanted_length = strlen(wanted);
    for (size_t at = 0; at + wanted_length <= strlen(value); ++at) {
        if (at != 0 && value[at - 1] != ' ')
            continue;
        size_t i = 0;
        for (; i < wanted_length; ++i) {
            char left = value[at + i];
            char right = wanted[i];
            if (left >= 'A' && left <= 'Z')
                left = (char)(left - 'A' + 'a');
            if (left != right)
                break;
        }
        if (i != wanted_length)
            continue;
        const char after = value[at + wanted_length];
        if (after == '\0' || after == ' ')
            return true;
    }
    return false;
}

static bool forbidden(const char *value)
{
    static const char *const patterns[] = {
        "/Users/", "/home/", "/var/", "/tmp/", "file://", "~/", "<loadExclusive"
    };
    for (size_t i = 0; i < sizeof(patterns) / sizeof(patterns[0]); ++i)
        if (strstr(value, patterns[i]) != NULL)
            return true;
    return false;
}

int main(int argc, char **argv)
{
    if (argc != 3) {
        fputs("usage: check-esde XML CORE_FILENAME\n", stderr);
        return 1;
    }
    FILE *file = fopen(argv[1], "rb");
    if (file == NULL) {
        fputs("Could not read the ES-DE file\n", stderr);
        return 1;
    }
    document_length = fread(document, 1, MAX_FILE + 1u, file);
    const bool read_error = ferror(file) != 0;
    if (fclose(file) != 0 || read_error || document_length == 0 ||
        document_length > MAX_FILE) {
        fputs("Could not read the ES-DE file\n", stderr);
        return 1;
    }
    document[document_length] = '\0';

    char core_token[MAX_VALUE];
    const int token_length = snprintf(core_token, sizeof(core_token),
                                      "%%CORE_RETROARCH%%/%s", argv[2]);
    if (token_length < 0 || (size_t)token_length >= sizeof(core_token)) {
        fputs("Core filename is too long\n", stderr);
        return 1;
    }

    frame stack[MAX_DEPTH];
    unsigned depth = 0;
    unsigned roots = 0;
    unsigned systems = 0;
    unsigned commands_seen = 0;
    unsigned names = 0;
    unsigned fullnames = 0;
    unsigned paths = 0;
    unsigned extensions = 0;
    unsigned platforms = 0;
    unsigned themes = 0;
    char name[MAX_VALUE] = "";
    char fullname[MAX_VALUE] = "";
    char path[MAX_VALUE] = "";
    char extension[MAX_VALUE] = "";
    char platform[MAX_VALUE] = "";
    char theme[MAX_VALUE] = "";
    command commands[MAX_COMMANDS];
    memset(commands, 0, sizeof(commands));

    size_t at = 0;
    while (at < document_length) {
        if (document[at] != '<') {
            ++at;
            continue;
        }
        if (starts_at(at, "<!--")) {
            const size_t close = find_from(at + 4u, "-->");
            if (close == document_length) {
                fputs("Unterminated comment\n", stderr);
                return 1;
            }
            at = close + 3u;
            continue;
        }
        if (starts_at(at, "<?")) {
            const size_t close = find_from(at + 2u, "?>");
            if (close == document_length) {
                fputs("Unterminated declaration\n", stderr);
                return 1;
            }
            at = close + 2u;
            continue;
        }
        if (starts_at(at, "<!")) {
            fputs("Unsupported markup declaration\n", stderr);
            return 1;
        }
        const size_t close = find_from(at + 1u, ">");
        if (close == document_length) {
            fputs("Unterminated tag\n", stderr);
            return 1;
        }
        size_t cursor = at + 1u;
        const bool closing = document[cursor] == '/';
        if (closing)
            ++cursor;
        while (cursor < close && space_char(document[cursor]))
            ++cursor;
        const size_t name_at = cursor;
        while (cursor < close && name_char(document[cursor]))
            ++cursor;
        const size_t name_length = cursor - name_at;
        if (name_length == 0 || name_length >= MAX_NAME) {
            fputs("Bad element name\n", stderr);
            return 1;
        }
        char element[MAX_NAME];
        memcpy(element, document + name_at, name_length);
        element[name_length] = '\0';

        if (closing) {
            if (depth == 0 || strcmp(stack[depth - 1u].name, element) != 0) {
                fputs("Unbalanced element\n", stderr);
                return 1;
            }
            --depth;
            const size_t text_at = stack[depth].text_at;
            if (strcmp(element, "name") == 0 && !copy_value(name, text_at, at))
                return 1;
            else if (strcmp(element, "fullname") == 0 && !copy_value(fullname, text_at, at))
                return 1;
            else if (strcmp(element, "path") == 0 && !copy_value(path, text_at, at))
                return 1;
            else if (strcmp(element, "extension") == 0 && !copy_value(extension, text_at, at))
                return 1;
            else if (strcmp(element, "platform") == 0 && !copy_value(platform, text_at, at))
                return 1;
            else if (strcmp(element, "theme") == 0 && !copy_value(theme, text_at, at))
                return 1;
            else if (strcmp(element, "command") == 0) {
                if (commands_seen == 0) {
                    fputs("A command closed before it opened\n", stderr);
                    return 1;
                }
                if (!copy_value(commands[commands_seen - 1u].text, text_at, at))
                    return 1;
            }
            at = close + 1u;
            continue;
        }

        bool self_closing = false;
        char label[MAX_VALUE] = "";
        size_t scan = cursor;
        while (scan < close) {
            while (scan < close && space_char(document[scan]))
                ++scan;
            if (scan >= close)
                break;
            if (document[scan] == '/') {
                self_closing = true;
                ++scan;
                continue;
            }
            const size_t attribute_at = scan;
            while (scan < close && name_char(document[scan]))
                ++scan;
            if (scan == attribute_at || scan >= close || document[scan] != '=') {
                fputs("Bad attribute\n", stderr);
                return 1;
            }
            const size_t attribute_length = scan - attribute_at;
            ++scan;
            if (scan >= close || document[scan] != '"') {
                fputs("Bad attribute value\n", stderr);
                return 1;
            }
            ++scan;
            const size_t value_at = scan;
            while (scan < close && document[scan] != '"')
                ++scan;
            if (scan >= close) {
                fputs("Unterminated attribute value\n", stderr);
                return 1;
            }
            if (attribute_length == 5u &&
                memcmp(document + attribute_at, "label", 5u) == 0) {
                const size_t value_length = scan - value_at;
                if (value_length == 0 || value_length >= MAX_VALUE) {
                    fputs("Bad label\n", stderr);
                    return 1;
                }
                memcpy(label, document + value_at, value_length);
                label[value_length] = '\0';
            }
            ++scan;
        }

        if (depth == 0) {
            ++roots;
            if (roots > 1u || strcmp(element, "systemList") != 0) {
                fputs("The root must be one systemList\n", stderr);
                return 1;
            }
        }
        if (strcmp(element, "system") == 0)
            ++systems;
        if (strcmp(element, "name") == 0)
            ++names;
        else if (strcmp(element, "fullname") == 0)
            ++fullnames;
        else if (strcmp(element, "path") == 0)
            ++paths;
        else if (strcmp(element, "extension") == 0)
            ++extensions;
        else if (strcmp(element, "platform") == 0)
            ++platforms;
        else if (strcmp(element, "theme") == 0)
            ++themes;
        else if (strcmp(element, "command") == 0) {
            if (commands_seen >= MAX_COMMANDS) {
                fputs("Too many commands\n", stderr);
                return 1;
            }
            ++commands_seen;
            memcpy(commands[commands_seen - 1u].label, label, sizeof(label));
        }

        if (!self_closing) {
            if (depth >= MAX_DEPTH) {
                fputs("Elements are nested too deeply\n", stderr);
                return 1;
            }
            memcpy(stack[depth].name, element, sizeof(element));
            stack[depth].text_at = close + 1u;
            ++depth;
        }
        at = close + 1u;
    }

    if (depth != 0 || roots != 1u) {
        fputs("Unbalanced document\n", stderr);
        return 1;
    }
    if (systems != 1u || names != 1u || fullnames != 1u || paths != 1u ||
        extensions != 1u || platforms != 1u || themes != 1u) {
        fputs("The virtualboy system needs one of each required element\n", stderr);
        return 1;
    }
    if (!equals(name, "virtualboy") || !equals(platform, "virtualboy") ||
        !equals(theme, "virtualboy")) {
        fputs("The system, platform and theme must be virtualboy\n", stderr);
        return 1;
    }
    if (!equals(path, "%ROMPATH%/virtualboy")) {
        fputs("The path must be %ROMPATH%/virtualboy\n", stderr);
        return 1;
    }
    if (!has_extension(extension, ".vb") || !has_extension(extension, ".vboy")) {
        fputs("The extension list must accept .vb and .vboy\n", stderr);
        return 1;
    }
    if (commands_seen == 0u) {
        fputs("The system needs a command\n", stderr);
        return 1;
    }
    for (unsigned i = 0; i < commands_seen; ++i)
        if (!contains(commands[i].text, "%ROM%")) {
            fputs("Every command must pass %ROM%\n", stderr);
            return 1;
        }
    if (!equals(commands[0].label, "CrimsonLad")) {
        fputs("The first command must be CrimsonLad\n", stderr);
        return 1;
    }
    if (!contains(commands[0].text, "%EMULATOR_RETROARCH%") ||
        !contains(commands[0].text, " -L ") ||
        !contains(commands[0].text, core_token)) {
        fputs("The first command must load the packaged core with -L\n", stderr);
        return 1;
    }
    if (forbidden(document)) {
        fputs("The file must not name a host path\n", stderr);
        return 1;
    }
    puts("ES-DE custom system passed");
    return 0;
}

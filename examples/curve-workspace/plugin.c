/* A workspace-only WASM module. The host performs the Float32 transform
   selected on the canvas. JSON string spans keep their original escaping. */
typedef struct { const char *data; int size; } Span;
static char transfer[65536] __attribute__((aligned(4)));
static char response[65536];
static int position, overflow;

__attribute__((export_name("yasip_alloc")))
int yasip_alloc(int size) {
    return size >= 0 && size <= (int)sizeof transfer ? (int)(unsigned long)transfer : -1;
}

static int length(const char *s) {
    int n = 0;
    while (s[n]) ++n;
    return n;
}

static int whitespace(char c) { return c == ' ' || c == '\r' || c == '\n' || c == '\t'; }
static int end_string(Span s, int i) {
    for (++i; i < s.size; ++i) {
        if (s.data[i] == '\\') ++i;
        else if (s.data[i] == '"') return i + 1;
    }
    return s.size;
}

static int end_value(Span s, int i) {
    if (s.data[i] == '"') return end_string(s, i);
    if (s.data[i] == '{' || s.data[i] == '[') {
        int depth = 0;
        while (i < s.size) {
            char c = s.data[i++];
            if (c == '"') i = end_string(s, i - 1);
            else if (c == '{' || c == '[') ++depth;
            else if ((c == '}' || c == ']') && --depth == 0) break;
        }
        return i;
    }
    while (i < s.size && s.data[i] != ',' && s.data[i] != '}' && !whitespace(s.data[i])) ++i;
    return i;
}

static int equals(Span s, const char *word) {
    if (s.size != length(word)) return 0;
    for (int i = 0; i < s.size; ++i) if (s.data[i] != word[i]) return 0;
    return 1;
}

static Span field(Span object, const char *name) {
    int i = 0;
    while (i < object.size && whitespace(object.data[i])) ++i;
    if (i == object.size || object.data[i++] != '{') return (Span){0, 0};
    while (i < object.size) {
        while (i < object.size && (whitespace(object.data[i]) || object.data[i] == ',')) ++i;
        if (i == object.size || object.data[i] != '"') break;
        int key_end = end_string(object, i);
        Span key = {object.data + i + 1, key_end - i - 2};
        i = key_end;
        while (i < object.size && (whitespace(object.data[i]) || object.data[i] == ':')) ++i;
        if (i >= object.size) break;
        int end = end_value(object, i);
        if (equals(key, name)) return (Span){object.data + i, end - i};
        if (end <= i) break;
        i = end;
    }
    return (Span){0, 0};
}

static Span string_body(Span s) {
    if (s.size < 2 || s.data[0] != '"' || s.data[s.size-1] != '"') return (Span){0, 0};
    return (Span){s.data + 1, s.size - 2};
}

static int digit(char c) { return c >= '0' && c <= '9'; }
static int string_units(Span json_body) {
    int units = 0;
    for (int i = 0; i < json_body.size; ++i) {
        unsigned char byte = (unsigned char)json_body.data[i];
        if (byte == '\\' && i + 1 < json_body.size) {
            if (json_body.data[++i] == 'u') i += 4;
            ++units;
        } else if ((byte & 0xc0) != 0x80) {
            units += byte >= 0xf0 ? 2 : 1;
        }
    }
    return units;
}
static double coordinate(Span s) {
    double value = 0, scale = 1;
    int i = 0;
    while (i < s.size && digit(s.data[i])) value = 10 * value + s.data[i++] - '0';
    if (i < s.size && s.data[i] == '.') {
        ++i;
        while (i < s.size && digit(s.data[i])) { scale *= 0.1; value += scale * (s.data[i++] - '0'); }
    }
    if (i < s.size && (s.data[i] == 'e' || s.data[i] == 'E')) {
        ++i;
        int negative = i < s.size && s.data[i] == '-';
        if (i < s.size && (s.data[i] == '-' || s.data[i] == '+')) ++i;
        int exponent = 0;
        while (i < s.size && digit(s.data[i]) && exponent < 324) exponent = exponent * 10 + s.data[i++] - '0';
        for (int j = 0; j < exponent && j < 324; ++j) value *= negative ? 0.1 : 10;
    }
    return value;
}

static void append(Span s) {
    if (s.size < 0 || s.size > (int)sizeof response - position) { overflow = 1; return; }
    for (int i = 0; i < s.size; ++i) response[position++] = s.data[i];
}
static void put(const char *s) { append((Span){s, length(s)}); }
static void three_digits(int n) {
    char digits[] = {(char)('0' + n / 100), (char)('0' + n / 10 % 10), (char)('0' + n % 10)};
    append((Span){digits, 3});
}
static void fraction(int n) {
    if (n >= 1000) put("1");
    else { put("0."); three_digits(n < 0 ? 0 : n); }
}

static void graph(int midpoint) {
    put("{\"kind\":\"canvas\",\"key\":2,\"text\":\"Кривая полутонов\",\"action\":\"point\","
        "\"style\":{\"width\":360,\"height\":210},\"commands\":["
        "{\"op\":\"rect\",\"x\":0,\"y\":0,\"width\":1,\"height\":1,\"fill\":\"#101923\"},"
        "{\"op\":\"line\",\"x1\":0,\"y1\":1,\"x2\":1,\"y2\":0,\"color\":\"#526572\"},"
        "{\"op\":\"polyline\",\"color\":\"#9CE1D8\",\"stroke\":2,\"points\":[");
    double m = midpoint * 0.001;
    for (int i = 0; i <= 32; ++i) {
        double x = i / 32.0;
        double y = ((m - 1) * x) / ((2 * m - 1) * x - m);
        if (i) put(",");
        put("["); fraction((int)(x * 1000 + 0.5)); put(","); fraction((int)((1 - y) * 1000 + 0.5)); put("]");
    }
    put("]}]}");
}

__attribute__((export_name("yasip_ui")))
int yasip_ui(int address, int input_size, int capacity) {
    if (input_size < 0 || input_size > capacity || capacity > (int)sizeof transfer) return -1;
    char *buffer = (char *)(unsigned long)address;
    Span request = {buffer, input_size};
    Span state = string_body(field(request, "state"));
    Span action = string_body(field(request, "action"));
    int midpoint = 230;
    Span note = {0, 0};
    if (state.size >= 4 && state.data[3] == '|' && digit(state.data[0]) && digit(state.data[1]) && digit(state.data[2])) {
        midpoint = (state.data[0] - '0') * 100 + (state.data[1] - '0') * 10 + state.data[2] - '0';
        note = (Span){state.data + 4, state.size - 4};
    }
    if (equals(action, "point")) {
        Span x = field(field(request, "pointer"), "x");
        if (x.size) midpoint = (int)(coordinate(x) * 1000 + 0.5);
    }
    if (midpoint < 20) midpoint = 20;
    if (midpoint > 980) midpoint = 980;
    if (equals(action, "note")) note = string_body(field(request, "value"));
    /* Reserve four UTF-16 units of the protocol state for the numeric prefix.
       Long notes still display in their native input, with a visible size message. */
    int too_long = string_units(note) > 8188 || note.size > (capacity - 4096) / 2;
    if (too_long) { note = string_body(field(request, "state")); if (note.size >= 4) { note.data += 4; note.size -= 4; } }
    position = 0; overflow = 0;
    put("{\"mode\":\"replace\",\"state\":\""); three_digits(midpoint); put("|"); append(note);
    put("\",\"surface\":{\"recoveryBar\":false},\"window\":{\"title\":\"MTF · "); fraction(midpoint);
    put("\",\"width\":1000,\"height\":670},\"layout\":{\"kind\":\"column\",\"style\":{\"padding\":14,\"gap\":10},\"children\":["
        "{\"kind\":\"row\",\"style\":{\"height\":42,\"gap\":8},\"children\":["
        "{\"kind\":\"button\",\"key\":4,\"text\":\"Открыть кадр\",\"command\":\"open\",\"style\":{\"width\":140}},"
        "{\"kind\":\"button\",\"key\":3,\"text\":\"Применить растяжку\",\"run\":{\"process\":\"histogram\",\"parameters\":[\"rgb\",\"0\",\"");
    fraction(midpoint);
    put("\",\"1\"]},\"style\":{\"width\":180}},"
        "{\"kind\":\"button\",\"key\":5,\"text\":\"История\",\"command\":\"history\",\"style\":{\"width\":90}},"
        "{\"kind\":\"button\",\"key\":6,\"text\":\"Отключить панель\",\"command\":\"detach\",\"style\":{\"width\":164}}]},"
        "{\"kind\":\"row\",\"style\":{\"gap\":12},\"children\":["
        "{\"kind\":\"preview\",\"key\":7,\"style\":{\"width\":540,\"height\":450}},"
        "{\"kind\":\"column\",\"style\":{\"width\":360,\"gap\":12},\"children\":[");
    graph(midpoint);
    put(",{\"kind\":\"text\",\"text\":\"Щёлкните на графике, чтобы задать полутона.\"},"
        "{\"kind\":\"input\",\"key\":1,\"text\":\"Заметка о кадре\",\"action\":\"note\",\"style\":{\"width\":352},\"value\":\"");
    append(note);
    put("\"}");
    if (too_long) put(",{\"kind\":\"text\",\"text\":\"Заметка слишком длинная для состояния панели.\"}");
    put("]}]},{\"kind\":\"status\"}]}}");
    if (overflow || position > capacity) return -1;
    for (int i = 0; i < position; ++i) buffer[i] = response[i];
    return position;
}

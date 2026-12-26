static char workspace[65536] __attribute__((aligned(4)));

__attribute__((export_name("yasip_alloc")))
int yasip_alloc(int bytes) {
    return bytes >= 0 && bytes <= (int)sizeof(workspace) ? (int)(unsigned long)workspace : -1;
}

static const char dock[] =
    "{\"mode\":\"append\",\"regions\":[{\"region\":\"toolbar\",\"operation\":\"prepend\",\"layout\":"
    "{\"kind\":\"button\",\"key\":1,\"text\":\"Настроить окно\",\"action\":\"configure\","
    "\"style\":{\"width\":138,\"background\":\"#255d62\",\"radius\":8}}}]}";

static const char unified[] =
    ",\"window\":{\"title\":\"YASIP · Компоновка окна\",\"chrome\":\"unified\","
    "\"titleVisible\":false,\"controlsVisible\":false,\"movableByBackground\":true,"
    "\"width\":960,\"height\":650,\"position\":{\"x\":0.5,\"y\":0.5}}";

#define BUTTON_STYLE ",\"style\":{\"height\":36,\"padding\":6,\"align\":\"center\",\"size\":13,\"radius\":8}}"

static const char toolsPanel[] =
    "{\"key\":100,\"title\":\"Инструменты наблюдений\",\"dismiss\":\"close-tools\","
    "\"width\":310,\"height\":194,\"anchor\":{\"x\":1,\"y\":0.14},"
    "\"layout\":{\"kind\":\"column\",\"style\":{\"gap\":8},\"children\":["
    "{\"kind\":\"button\",\"key\":101,\"text\":\"Подогнать кадр\",\"command\":\"zoom-fit\"" BUTTON_STYLE ","
    "{\"kind\":\"button\",\"key\":102,\"text\":\"Масштаб 1:1\",\"command\":\"zoom-actual\"" BUTTON_STYLE ","
    "{\"kind\":\"button\",\"key\":103,\"text\":\"Статистика участка\",\"command\":\"statistics\"" BUTTON_STYLE "]}}";

static const char framePanel[] =
    "{\"key\":200,\"title\":\"Оформление окна\",\"dismiss\":\"close-frame\","
    "\"width\":380,\"height\":206,\"modal\":true,"
    "\"layout\":{\"kind\":\"column\",\"style\":{\"gap\":10},\"children\":["
    "{\"kind\":\"text\",\"text\":\"Выберите оформление заголовка. Рабочие инструменты останутся на месте.\","
    "\"style\":{\"size\":14,\"color\":\"#ccd9e4\"}},"
    "{\"kind\":\"button\",\"key\":201,\"text\":\"Системное оформление\",\"action\":\"restore-frame\"" BUTTON_STYLE ","
    "{\"kind\":\"button\",\"key\":202,\"text\":\"Единая поверхность\",\"action\":\"unify-frame\"" BUTTON_STYLE "]}}";

static const char *find(const char *request, int length, const char *term, int termLength) {
    for (int i = 0; i <= length - termLength; ++i) {
        int j = 0;
        while (j < termLength && request[i + j] == term[j]) ++j;
        if (j == termLength) return request + i + termLength;
    }
    return 0;
}

static int readDigits(const char *start, const char *end) {
    int value = 0;
    for (const char *p = start; p && p < end && *p >= '0' && *p <= '9'; ++p) {
        value = value * 10 + *p - '0';
        if (value > 10000) break;
    }
    return value;
}

typedef struct {
    char *data;
    int capacity;
    int length;
} Reply;

static void add(Reply *reply, const char *text) {
    while (*text) {
        if (reply->length >= reply->capacity) {
            reply->length = -1;
            return;
        }
        if (reply->length < 0) return;
        reply->data[reply->length++] = *text++;
    }
}

#define READ(literal) find(buffer, inputLength, literal, sizeof(literal) - 1)

__attribute__((export_name("yasip_ui")))
int yasip_ui(int address, int inputLength, int capacity) {
    enum { Custom = 1, Tools = 2, Frame = 4 };
    char *buffer = (char *)(unsigned long)address;
    if (inputLength < 0 || inputLength > capacity || capacity > (int)sizeof(workspace)) return -1;
    int state = readDigits(READ("\"state\":\""), buffer + inputLength);
    if (state < 0 || state > 7) state = 0;
    const int configure = !!READ("\"action\":\"configure\"");
    const int unify = !!READ("\"action\":\"unify-frame\"");
    const int restore = !!READ("\"action\":\"restore-frame\"");
    const char *dimensions = READ("\"window\":{\"width\":");
    const int width = readDigits(dimensions, buffer + inputLength);
    if (configure) state |= Custom;
    if (READ("\"action\":\"toggle-tools\"")) state ^= Tools;
    if (READ("\"action\":\"open-frame\"")) state |= Frame;
    if (READ("\"action\":\"close-tools\"")) state &= ~Tools;
    if (READ("\"action\":\"close-frame\"") || restore || unify) state &= ~Frame;

    Reply reply = {buffer, capacity, 0};
    if (!(state & Custom)) {
        add(&reply, dock);
        return reply.length;
    }
    const char saved[] = {(char)('0' + state), 0};
    add(&reply, "{\"mode\":\"replace\",\"state\":\"");
    add(&reply, saved);
    add(&reply, "\",\"surface\":{\"observeWindow\":true,\"recoveryBar\":false,\"padding\":0,\"background\":\"#101c29\"}");
    if (configure || unify) add(&reply, unified);
    if (restore) add(&reply, ",\"window\":{\"reset\":true}");

    add(&reply, ",\"layout\":{\"kind\":\"column\",\"style\":{\"padding\":14,\"gap\":10},\"children\":[{\"kind\":\"");
    add(&reply, width > 0 && width < 720 ? "column" : "row");
    add(&reply, "\",\"style\":{\"gap\":6},\"children\":["
        "{\"kind\":\"button\",\"key\":10,\"text\":\"Открыть кадр\",\"command\":\"open\"" BUTTON_STYLE ","
        "{\"kind\":\"button\",\"key\":11,\"text\":\"");
    add(&reply, state & Tools ? "Свернуть инструменты" : "Открыть инструменты");
    add(&reply, "\",\"action\":\"toggle-tools\"" BUTTON_STYLE ","
        "{\"kind\":\"button\",\"key\":12,\"text\":\"Параметры окна\",\"action\":\"open-frame\"" BUTTON_STYLE ","
        "{\"kind\":\"button\",\"key\":13,\"text\":\"Пакетная обработка\",\"command\":\"batch\"" BUTTON_STYLE ","
        "{\"kind\":\"button\",\"key\":14,\"text\":\"Вернуть YASIP\",\"command\":\"detach\"" BUTTON_STYLE "]},"
        "{\"kind\":\"preview\",\"key\":15},{\"kind\":\"status\",\"style\":{\"size\":12,\"lines\":1}}]}");

    add(&reply, ",\"panels\":[");
    if (state & Tools) add(&reply, toolsPanel);
    if ((state & Tools) && (state & Frame)) add(&reply, ",");
    if (state & Frame) add(&reply, framePanel);
    add(&reply, "]}");
    return reply.length;
}

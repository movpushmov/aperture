#include "../linear-gain/plugin.c"

#define BUTTON_STYLE "\"style\":{\"width\":160,\"height\":35,\"radius\":7,\"align\":\"center\"," \
    "\"background\":\"#27443e\",\"color\":\"#d9f8ec\"}"
#define EXPAND "{\"kind\":\"button\",\"key\":1,\"text\":\"Своя компоновка\",\"action\":\"expand\"," BUTTON_STYLE "}"
#define COLLAPSE "{\"kind\":\"button\",\"key\":2,\"text\":\"Вернуть панель\",\"action\":\"collapse\"," BUTTON_STYLE "}"
#define GAIN "{\"kind\":\"button\",\"key\":3,\"text\":\"Усилить ×1,5\",\"action\":\"gain\"," BUTTON_STYLE "}"
#define OPEN "{\"kind\":\"button\",\"key\":4,\"text\":\"Открыть кадр\",\"command\":\"open\"," BUTTON_STYLE "}"
#define SAVE "{\"kind\":\"button\",\"key\":5,\"text\":\"Сохранить кадр\",\"command\":\"save\"," BUTTON_STYLE "}"

static const char panel[] =
    "{\"mode\":\"append\",\"placement\":\"toolbar\",\"state\":\"panel\","
    "\"window\":{\"title\":\"YASIP — Панель астронома\",\"width\":1120,\"height\":720},"
    "\"layout\":{\"kind\":\"row\",\"style\":{\"height\":47,\"gap\":8,\"align\":\"center\"},\"children\":["
    EXPAND "," GAIN "]}";

static const char lab[] =
    "{\"mode\":\"replace\",\"state\":\"lab\","
    "\"window\":{\"title\":\"YASIP — Лаборатория\",\"width\":980,\"height\":680},"
    "\"layout\":{\"kind\":\"column\",\"style\":{\"padding\":14,\"gap\":10,\"background\":\"#10231e\",\"radius\":12},"
    "\"children\":["
    "{\"kind\":\"row\",\"style\":{\"height\":40,\"gap\":8,\"align\":\"center\"},\"children\":["
    OPEN "," SAVE "," GAIN "," COLLAPSE "]},"
    "{\"kind\":\"row\",\"style\":{\"gap\":12},\"children\":["
    "{\"kind\":\"preview\",\"key\":6,\"style\":{\"width\":665,\"height\":463}},"
    "{\"kind\":\"inspector\",\"key\":7}]},"
    "{\"kind\":\"status\",\"style\":{\"color\":\"#bcdfd2\",\"lines\":1,\"size\":12}}]}";

static int contains(const char *text, int length, const char *word, int word_length) {
    for (int i = 0; i <= length - word_length; ++i) {
        int j = 0;
        while (j < word_length && text[i + j] == word[j]) ++j;
        if (j == word_length) return 1;
    }
    return 0;
}

#define HAS(text, length, literal) contains(text, length, literal, sizeof(literal) - 1)

__attribute__((export_name("yasip_ui")))
int yasip_ui(int ptr, int input_length, int capacity) {
    char *buffer = (char *)(unsigned long)ptr;
    int full = HAS(buffer, input_length, "\"state\":\"lab\"");
    if (HAS(buffer, input_length, "\"action\":\"expand\"")) full = 1;
    if (HAS(buffer, input_length, "\"action\":\"collapse\"")) full = 0;
    const int gain = HAS(buffer, input_length, "\"action\":\"gain\"");

    const char *layout = full ? lab : panel;
    const int length = full ? sizeof(lab) - 1 : sizeof(panel) - 1;
    static const char apply[] = ",\"apply\":{\"value\":1.5}";
    const int total = length + (gain ? sizeof(apply) - 1 : 0);
    if (total >= capacity) return -1;

    for (int i = 0; i < length; ++i) buffer[i] = layout[i];
    if (gain) {
        for (int i = 0; i < (int)sizeof(apply) - 1; ++i) buffer[length + i] = apply[i];
    }
    buffer[total] = '}';
    return total + 1;
}

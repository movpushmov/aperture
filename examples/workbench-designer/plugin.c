static char workspace[65536] __attribute__((aligned(4)));

__attribute__((export_name("yasip_alloc")))
int yasip_alloc(int bytes) {
    return bytes >= 0 && bytes <= (int)sizeof(workspace) ? (int)(unsigned long)workspace : -1;
}

static const char dock[] =
    "{\"mode\":\"append\",\"state\":\"dock\","
    "\"surface\":{\"background\":\"#182527\"},"
    "\"window\":{\"title\":\"YASIP · Обсерватория\",\"titleVisible\":true,\"resizable\":true},"
    "\"regions\":["
      "{\"region\":\"toolbar\",\"operation\":\"prepend\",\"layout\":"
        "{\"kind\":\"button\",\"key\":1,\"text\":\"Студия\",\"action\":\"studio\","
        "\"style\":{\"width\":96,\"radius\":7,\"background\":\"#326567\"}}},"
      "{\"region\":\"status\",\"operation\":\"replace\",\"layout\":"
        "{\"kind\":\"status\",\"style\":{\"size\":12,\"color\":\"#bad8c4\"}}}"
    "]}";

#define STUDIO_BEGIN(state, checked) \
    "{\"mode\":\"replace\",\"state\":\"" state "\"," \
    "\"surface\":{\"padding\":0,\"gap\":0,\"recoveryBar\":false,\"background\":\"#122322\"}," \
    "\"window\":{\"title\":\"Студия наблюдений\",\"width\":940,\"height\":640," \
        "\"position\":{\"x\":1,\"y\":0.5},\"titleVisible\":false,\"resizable\":false}," \
    "\"layout\":{\"kind\":\"column\",\"style\":{\"padding\":18,\"gap\":12},\"children\":[" \
      "{\"kind\":\"row\",\"style\":{\"height\":42,\"gap\":8,\"align\":\"center\"},\"children\":[" \
        "{\"kind\":\"button\",\"key\":2,\"text\":\"Открыть кадр\",\"command\":\"open\",\"style\":{\"width\":136}}," \
        "{\"kind\":\"button\",\"key\":3,\"text\":\"Процессы\",\"command\":\"processes\",\"style\":{\"width\":112}}," \
        "{\"kind\":\"toggle\",\"key\":4,\"text\":\"Инспектор\",\"action\":\"inspector\",\"value\":" checked "," \
          "\"style\":{\"width\":154}}," \
        "{\"kind\":\"button\",\"key\":5,\"text\":\"Панель YASIP\",\"action\":\"dock\",\"style\":{\"width\":124}}," \
        "{\"kind\":\"button\",\"key\":6,\"text\":\"Отключить студию\",\"command\":\"detach\",\"style\":{\"width\":174}}]}," \
      "{\"kind\":\"row\",\"style\":{\"height\":36,\"gap\":8},\"children\":[" \
        "{\"kind\":\"button\",\"key\":10,\"text\":\"Растянуть стек\"," \
          "\"run\":{\"process\":\"histogram\",\"parameters\":[\"rgb\",\"0\",\"0.23\",\"1\"]},\"style\":{\"width\":150}}," \
        "{\"kind\":\"button\",\"key\":11,\"text\":\"Назад\",\"command\":\"undo\",\"style\":{\"width\":80}}," \
        "{\"kind\":\"button\",\"key\":12,\"text\":\"Вперёд\",\"command\":\"redo\",\"style\":{\"width\":80}}," \
        "{\"kind\":\"button\",\"key\":13,\"text\":\"Журнал\",\"command\":\"history\",\"style\":{\"width\":86}}," \
        "{\"kind\":\"button\",\"key\":19,\"text\":\"Экспорт кадров…\",\"command\":\"export-frames\",\"style\":{\"width\":150}}," \
        "{\"kind\":\"button\",\"key\":20,\"text\":\"Области\",\"command\":\"navigation\",\"style\":{\"width\":96}}," \
        "{\"kind\":\"button\",\"key\":21,\"text\":\"1:1\",\"command\":\"zoom-actual\",\"style\":{\"width\":55}}," \
        "{\"kind\":\"button\",\"key\":22,\"text\":\"Статистика\",\"command\":\"statistics\",\"style\":{\"width\":114}}]}," \
      "{\"kind\":\"row\",\"style\":{\"height\":36,\"gap\":8},\"children\":[" \
        "{\"kind\":\"button\",\"key\":14,\"text\":\"Кадры и проект\",\"command\":\"documents\",\"style\":{\"width\":145}}," \
        "{\"kind\":\"button\",\"key\":15,\"text\":\"Предыдущий кадр\",\"command\":\"previous-view\",\"style\":{\"width\":158}}," \
        "{\"kind\":\"button\",\"key\":16,\"text\":\"Следующий кадр\",\"command\":\"next-view\",\"style\":{\"width\":150}}," \
        "{\"kind\":\"button\",\"key\":17,\"text\":\"Копия кадра\",\"command\":\"duplicate-view\",\"style\":{\"width\":130}}," \
        "{\"kind\":\"button\",\"key\":18,\"text\":\"Наложение маски\",\"command\":\"toggle-mask-overlay\",\"style\":{\"width\":160}}," \
        "{\"kind\":\"button\",\"key\":23,\"text\":\"Центр 4×\",\"view\":{\"zoom\":4,\"centerX\":0.5,\"centerY\":0.5},\"style\":{\"width\":100}}]}," \
      "{\"kind\":\"row\",\"style\":{\"gap\":10},\"children\":["

#define PREVIEW "{\"kind\":\"preview\",\"key\":7,\"style\":{\"height\":408"
#define STUDIO_END "]},{\"kind\":\"status\",\"style\":{\"color\":\"#bad8c4\",\"size\":12,\"lines\":1}}]}}"

static const char studio[] = STUDIO_BEGIN("studio", "false")
    PREVIEW ",\"width\":894}}" STUDIO_END;

static const char studioWithInspector[] = STUDIO_BEGIN("studio-inspector", "true")
    PREVIEW ",\"width\":638}},{\"kind\":\"inspector\",\"key\":8}" STUDIO_END;

static int contains(const char *text, int length, const char *word, int wordLength) {
    for (int i = 0; i <= length - wordLength; ++i) {
        int j = 0;
        while (j < wordLength && text[i + j] == word[j]) ++j;
        if (j == wordLength) return 1;
    }
    return 0;
}

#define HAS(literal) contains(buffer, inputLength, literal, sizeof(literal) - 1)

__attribute__((export_name("yasip_ui")))
int yasip_ui(int address, int inputLength, int capacity) {
    char *buffer = (char *)(unsigned long)address;
    int inStudio = HAS("\"state\":\"studio\"") || HAS("\"state\":\"studio-inspector\"");
    int inspector = HAS("\"state\":\"studio-inspector\"");
    if (HAS("\"action\":\"studio\"")) inStudio = 1;
    if (HAS("\"action\":\"dock\"")) inStudio = 0;
    if (HAS("\"event\":\"change\"") && HAS("\"action\":\"inspector\"")) {
        inspector = HAS("\"value\":true");
    }

    const char *reply = dock;
    int length = sizeof(dock) - 1;
    if (inStudio && inspector) {
        reply = studioWithInspector;
        length = sizeof(studioWithInspector) - 1;
    } else if (inStudio) {
        reply = studio;
        length = sizeof(studio) - 1;
    }
    if (length > capacity) return -1;
    for (int i = 0; i < length; ++i) buffer[i] = reply[i];
    return length;
}

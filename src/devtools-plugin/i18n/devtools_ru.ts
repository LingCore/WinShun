<?xml version="1.0" encoding="utf-8"?>
<!DOCTYPE TS>
<TS version="2.1" language="ru" sourcelanguage="zh_CN">
<context>
    <name>DevTools</name>
    <message>
        <location filename="../DevMain.cpp" line="369"/>
        <source>JSON 有错误：%1（第 %2 行第 %3 列）</source>
        <translation>Ошибка JSON: %1 (строка %2, столбец %3)</translation>
    </message>
    <message>
        <location filename="../DevMain.cpp" line="404"/>
        <source>这段文字不是有效的 JSON</source>
        <translation>Этот текст не является валидным JSON</translation>
    </message>
</context>
<context>
    <name>Json</name>
    <message>
        <location filename="../Json.cpp" line="190"/>
        <source>嵌套太深（超过 %1 层）</source>
        <translation>Слишком глубокое вложение (более %1 уровней)</translation>
    </message>
    <message>
        <location filename="../Json.cpp" line="193"/>
        <source>这里应该有一个值，但内容已经结束</source>
        <translation>Здесь ожидается значение, но текст уже закончился</translation>
    </message>
    <message>
        <location filename="../Json.cpp" line="210"/>
        <source>这里应该是一个值：对象、数组、字符串、数字、true、false 或 null</source>
        <translation>Здесь ожидается значение: объект, массив, строка, число, true, false или null</translation>
    </message>
    <message>
        <location filename="../Json.cpp" line="225"/>
        <location filename="../Json.cpp" line="253"/>
        <source>对象没有结束，缺少 }</source>
        <translation>Объект не закрыт: отсутствует }</translation>
    </message>
    <message>
        <location filename="../Json.cpp" line="242"/>
        <source>这里应该是一个键，用双引号括起来</source>
        <translation>Ожидается имя, заключенное в двойные кавычки</translation>
    </message>
    <message>
        <location filename="../Json.cpp" line="246"/>
        <source>键“%1”后面缺少冒号</source>
        <translation>Отсутствует двоеточие после имени &quot;%1&quot;</translation>
    </message>
    <message>
        <location filename="../Json.cpp" line="263"/>
        <location filename="../Json.cpp" line="299"/>
        <source>这一行末尾缺少逗号</source>
        <translation>Отсутствует запятая в конце этой строки</translation>
    </message>
    <message>
        <location filename="../Json.cpp" line="264"/>
        <source>缺少逗号或 }</source>
        <translation>Отсутствует запятая или }</translation>
    </message>
    <message>
        <location filename="../Json.cpp" line="289"/>
        <source>数组没有结束，缺少 ]</source>
        <translation>Массив не закрыт: отсутствует ]</translation>
    </message>
    <message>
        <location filename="../Json.cpp" line="300"/>
        <source>缺少逗号或 ]</source>
        <translation>Отсутствует запятая или ]</translation>
    </message>
    <message>
        <location filename="../Json.cpp" line="338"/>
        <source>\u 后面要有 4 位十六进制数</source>
        <translation>После \u должно быть 4 шестнадцатеричных цифры</translation>
    </message>
    <message>
        <location filename="../Json.cpp" line="346"/>
        <source>\x 后面要有 2 位十六进制数</source>
        <translation>После \x должно быть 2 шестнадцатеричных цифры</translation>
    </message>
    <message>
        <location filename="../Json.cpp" line="353"/>
        <source>转义写法不对：\%1</source>
        <translation>Неверная управляющая последовательность: \%1</translation>
    </message>
    <message>
        <location filename="../Json.cpp" line="360"/>
        <location filename="../Json.cpp" line="365"/>
        <source>字符串没有结束，缺少 %1</source>
        <translation>Строка не закрыта: отсутствует %1</translation>
    </message>
    <message>
        <location filename="../Json.cpp" line="362"/>
        <source>字符串里的控制字符要写成转义</source>
        <translation>Контрольные символы в строке должны быть escape-обработаны</translation>
    </message>
    <message>
        <location filename="../Json.cpp" line="387"/>
        <location filename="../Json.cpp" line="405"/>
        <source>数字写法不对</source>
        <translation>Неверное число</translation>
    </message>
    <message>
        <location filename="../Json.cpp" line="395"/>
        <source>数字写法不对：小数点后面要有数字</source>
        <translation>Неверное число: после десятичного точки должны быть цифры</translation>
    </message>
    <message>
        <location filename="../Json.cpp" line="402"/>
        <source>数字写法不对：指数要有数字</source>
        <translation>Неверное число: в экспоненте должны быть цифры</translation>
    </message>
    <message>
        <location filename="../Json.cpp" line="430"/>
        <source>“%1”不是 JSON 的值，文字要用引号括起来</source>
        <translation>«%1» не является значением JSON; текст должен быть в кавычках</translation>
    </message>
    <message numerus="yes">
        <location filename="../Json.cpp" line="567"/>
        <source>从 %n 行日志里各取出一段 JSON，合成数组显示</source>
        <translation>
            <numerusform>Из каждой из %n строки журнала извлечён JSON. Показан общий массив</numerusform>
            <numerusform>Из каждой из %n строк журнала извлечён JSON. Показан общий массив</numerusform>
            <numerusform>Из каждой из %n строк журнала извлечён JSON. Показан общий массив</numerusform>
        </translation>
    </message>
    <message numerus="yes">
        <location filename="../Json.cpp" line="568"/>
        <source>共 %n 行，每行一段 JSON，合成数组显示</source>
        <translation>
            <numerusform>%n строка с JSON. Показан общий массив</numerusform>
            <numerusform>%n строки с JSON. Показан общий массив</numerusform>
            <numerusform>%n строк с JSON. Показан общий массив</numerusform>
        </translation>
    </message>
    <message numerus="yes">
        <location filename="../Json.cpp" line="570"/>
        <source>%n 行不是 JSON，没有读</source>
        <translation>
            <numerusform>Пропущено из-за неверного JSON: %n строка</numerusform>
            <numerusform>Пропущено из-за неверного JSON: %n строки</numerusform>
            <numerusform>Пропущено из-за неверного JSON: %n строк</numerusform>
        </translation>
    </message>
    <message>
        <location filename="../Json.cpp" line="588"/>
        <source>去掉了外面的引号和转义</source>
        <translation>Убраны внешние кавычки и escape-обработка</translation>
    </message>
    <message>
        <location filename="../Json.cpp" line="596"/>
        <source>按宽松写法读取：%1</source>
        <translation>Читать с лакими синтаксисом: %1</translation>
    </message>
    <message>
        <location filename="../Json.cpp" line="676"/>
        <source>内容太大，最多读 %1 MB</source>
        <translation>Слишком большое: можно прочитать максимум %1 МБ</translation>
    </message>
    <message>
        <location filename="../Json.cpp" line="699"/>
        <source>去掉了转义（\&quot;）</source>
        <translation>Убрали экранирование (\\)</translation>
    </message>
    <message numerus="yes">
        <location filename="../Json.cpp" line="721"/>
        <source>跳过了前面 %n 个字符</source>
        <translation>
            <numerusform>В начале пропущен %n символ</numerusform>
            <numerusform>В начале пропущено %n символа</numerusform>
            <numerusform>В начале пропущено %n символов</numerusform>
        </translation>
    </message>
    <message numerus="yes">
        <location filename="../Json.cpp" line="723"/>
        <source>后面还有 %n 个字符没有读</source>
        <translation>
            <numerusform>%n символ не прочитан</numerusform>
            <numerusform>%n символа не прочитано</numerusform>
            <numerusform>%n символов не прочитано</numerusform>
        </translation>
    </message>
    <message>
        <location filename="../Json.cpp" line="727"/>
        <source>值的后面还有多余的内容</source>
        <translation>Лишний контент после значения</translation>
    </message>
    <message numerus="yes">
        <location filename="../Json.cpp" line="781"/>
        <source>对象 · %n 个键</source>
        <translation>
            <numerusform>объект · %n ключ</numerusform>
            <numerusform>объект · %n ключа</numerusform>
            <numerusform>объект · %n ключей</numerusform>
        </translation>
    </message>
    <message numerus="yes">
        <location filename="../Json.cpp" line="782"/>
        <source>数组 · %n 项</source>
        <translation>
            <numerusform>массив · %n элемент</numerusform>
            <numerusform>массив · %n элемента</numerusform>
            <numerusform>массив · %n элементов</numerusform>
        </translation>
    </message>
    <message numerus="yes">
        <location filename="../Json.cpp" line="783"/>
        <source>字符串 · %n 个字</source>
        <translation>
            <numerusform>строка · %n символ</numerusform>
            <numerusform>строка · %n символа</numerusform>
            <numerusform>строка · %n символов</numerusform>
        </translation>
    </message>
    <message>
        <location filename="../Json.cpp" line="784"/>
        <source>数字</source>
        <translation>число</translation>
    </message>
    <message>
        <location filename="../Json.cpp" line="785"/>
        <source>布尔值</source>
        <translation>логическое значение</translation>
    </message>
    <message>
        <location filename="../Json.cpp" line="795"/>
        <source>注释</source>
        <translation>комментарии</translation>
    </message>
    <message>
        <location filename="../Json.cpp" line="797"/>
        <source>单引号</source>
        <translation>одинарные кавычки</translation>
    </message>
    <message>
        <location filename="../Json.cpp" line="799"/>
        <source>没加引号的键</source>
        <translation>ключи без кавычек</translation>
    </message>
    <message>
        <location filename="../Json.cpp" line="801"/>
        <source>多余的逗号</source>
        <translation>лишние запятые</translation>
    </message>
    <message>
        <location filename="../Json.cpp" line="806"/>
        <source>、</source>
        <translation>,</translation>
    </message>
</context>
<context>
    <name>JsonFile</name>
    <message>
        <location filename="../JsonTool.cpp" line="30"/>
        <source>打不开“%1”：%2</source>
        <translation>Не удалось открыть &quot;%1&quot;: %2</translation>
    </message>
    <message>
        <location filename="../JsonTool.cpp" line="35"/>
        <source>“%1”有 %2，太大了：最多 32 MB</source>
        <translation>&quot;%1&quot; — %2, слишком большое: максимум 32 МБ</translation>
    </message>
</context>
<context>
    <name>JsonRow</name>
    <message numerus="yes">
        <location filename="../qml/JsonRow.qml" line="134"/>
        <source>%n 个键</source>
        <translation>
            <numerusform>%n ключ</numerusform>
            <numerusform>%n ключа</numerusform>
            <numerusform>%n ключей</numerusform>
        </translation>
    </message>
    <message numerus="yes">
        <location filename="../qml/JsonRow.qml" line="134"/>
        <source>%n 项</source>
        <translation>
            <numerusform>%n элемент</numerusform>
            <numerusform>%n элемента</numerusform>
            <numerusform>%n элементов</numerusform>
        </translation>
    </message>
</context>
<context>
    <name>JsonTextPane</name>
    <message>
        <location filename="../qml/JsonTextPane.qml" line="73"/>
        <source>JSON 原文</source>
        <translation>JSON-текст</translation>
    </message>
    <message>
        <location filename="../qml/JsonTextPane.qml" line="87"/>
        <source>在这里粘贴或输入 JSON</source>
        <translation>Вставьте или введите JSON здесь</translation>
    </message>
    <message>
        <location filename="../qml/JsonTextPane.qml" line="120"/>
        <source>原文有 %1，太长了，这里不显示</source>
        <translation>Текст %1, слишком длинный, чтобы показывать здесь</translation>
    </message>
    <message>
        <location filename="../qml/JsonTextPane.qml" line="129"/>
        <source>右边照样能查看、搜索；“复制”菜单能复制格式化或压缩后的全部内容</source>
        <translation>Можно посмотреть и поискать справа; меню &quot;Копировать&quot; копирует весь контент, отформатированный или минифицированный</translation>
    </message>
</context>
<context>
    <name>JsonToolbar</name>
    <message>
        <location filename="../qml/JsonToolbar.qml" line="78"/>
        <source>粘贴</source>
        <translation>Вставить</translation>
    </message>
    <message>
        <location filename="../qml/JsonToolbar.qml" line="79"/>
        <source>换成剪贴板里的内容（Ctrl+V）</source>
        <translation>Заменить на содержимое буфера обмена (Ctrl+V)</translation>
    </message>
    <message>
        <location filename="../qml/JsonToolbar.qml" line="84"/>
        <source>格式化</source>
        <translation>Форматировать</translation>
    </message>
    <message>
        <location filename="../qml/JsonToolbar.qml" line="86"/>
        <source>原文换成缩进排好的 JSON</source>
        <translation>Заменить текст на отформатированный JSON</translation>
    </message>
    <message>
        <location filename="../qml/JsonToolbar.qml" line="91"/>
        <source>压缩</source>
        <translation>Минифицировать</translation>
    </message>
    <message>
        <location filename="../qml/JsonToolbar.qml" line="93"/>
        <source>原文换成一行，去掉空白</source>
        <translation>Заменить текст на одну строку, без пробелов</translation>
    </message>
    <message>
        <location filename="../qml/JsonToolbar.qml" line="106"/>
        <source>全部展开</source>
        <translation>Развернуть всё</translation>
    </message>
    <message>
        <location filename="../qml/JsonToolbar.qml" line="112"/>
        <source>全部折叠</source>
        <translation>Свернуть всё</translation>
    </message>
    <message>
        <location filename="../qml/JsonToolbar.qml" line="118"/>
        <source>隐藏原文</source>
        <translation>Скрыть текст</translation>
    </message>
    <message>
        <location filename="../qml/JsonToolbar.qml" line="118"/>
        <source>显示原文</source>
        <translation>Показать текст</translation>
    </message>
    <message>
        <location filename="../qml/JsonToolbar.qml" line="167"/>
        <location filename="../qml/JsonToolbar.qml" line="190"/>
        <source>搜索键名和值</source>
        <translation>Поиск имен и значений</translation>
    </message>
    <message>
        <location filename="../qml/JsonToolbar.qml" line="204"/>
        <source>无结果</source>
        <translation>Ничего не найдено</translation>
    </message>
    <message>
        <location filename="../qml/JsonToolbar.qml" line="216"/>
        <source>上一个（Shift+Enter）</source>
        <translation>Предыдущий (Shift+Enter)</translation>
    </message>
    <message>
        <location filename="../qml/JsonToolbar.qml" line="217"/>
        <source>下一个（Enter）</source>
        <translation>Следующий (Enter)</translation>
    </message>
    <message>
        <location filename="../qml/JsonToolbar.qml" line="242"/>
        <source>复制</source>
        <translation>Копировать</translation>
    </message>
    <message>
        <location filename="../qml/JsonToolbar.qml" line="252"/>
        <source>复制格式化的 JSON</source>
        <translation>Копировать отформатированный JSON</translation>
    </message>
    <message>
        <location filename="../qml/JsonToolbar.qml" line="253"/>
        <source>复制压缩的 JSON</source>
        <translation>Скопировать минифицированный JSON</translation>
    </message>
    <message>
        <location filename="../qml/JsonToolbar.qml" line="254"/>
        <source>复制转义后的 JSON</source>
        <translation>Скопировать экранированный JSON</translation>
    </message>
</context>
<context>
    <name>JsonTreePane</name>
    <message>
        <location filename="../qml/JsonTreePane.qml" line="84"/>
        <source>复制值（格式化的 JSON）</source>
        <translation>Скопировать значение (форматированный JSON)</translation>
    </message>
    <message>
        <location filename="../qml/JsonTreePane.qml" line="84"/>
        <source>复制值</source>
        <translation>Скопировать значение</translation>
    </message>
    <message>
        <location filename="../qml/JsonTreePane.qml" line="86"/>
        <source>复制键名</source>
        <translation>Скопировать имя</translation>
    </message>
    <message>
        <location filename="../qml/JsonTreePane.qml" line="87"/>
        <source>复制路径</source>
        <translation>Скопировать путь</translation>
    </message>
    <message>
        <location filename="../qml/JsonTreePane.qml" line="89"/>
        <source>复制压缩的 JSON</source>
        <translation>Скопировать минифицированный JSON</translation>
    </message>
    <message>
        <location filename="../qml/JsonTreePane.qml" line="90"/>
        <source>展开所有子项</source>
        <translation>Развернуть все элементы</translation>
    </message>
    <message>
        <location filename="../qml/JsonTreePane.qml" line="91"/>
        <source>折叠所有子项</source>
        <translation>Свернуть все элементы</translation>
    </message>
    <message>
        <location filename="../qml/JsonTreePane.qml" line="116"/>
        <source>JSON 树</source>
        <translation>JSON-дерево</translation>
    </message>
    <message>
        <location filename="../qml/JsonTreePane.qml" line="192"/>
        <source>粘贴 JSON 就能看</source>
        <translation>Вставьте JSON, чтобы просмотреть</translation>
    </message>
    <message>
        <location filename="../qml/JsonTreePane.qml" line="202"/>
        <source>日志里夹着的、转义过的、一行一段的 JSON 都能认出来。
也可以把 .json 文件拖到窗口里。</source>
        <translation>JSON, вставленный в логи, экранированный JSON и JSON по одной строке на строку распознаются.
Вы также можете перетащить файл .json в окно.</translation>
    </message>
    <message>
        <location filename="../qml/JsonTreePane.qml" line="212"/>
        <source>粘贴 (Ctrl+V)</source>
        <translation>Вставить (Ctrl+V)</translation>
    </message>
    <message>
        <location filename="../qml/JsonTreePane.qml" line="232"/>
        <source>不是有效的 JSON</source>
        <translation>Неверный JSON</translation>
    </message>
    <message>
        <location filename="../qml/JsonTreePane.qml" line="242"/>
        <source>第 %1 行第 %2 列：%3</source>
        <translation>Строка %1, столбец %2: %3</translation>
    </message>
    <message>
        <location filename="../qml/JsonTreePane.qml" line="253"/>
        <source>在原文中定位</source>
        <translation>Показать в тексте</translation>
    </message>
</context>
<context>
    <name>JsonWindow</name>
    <message>
        <location filename="../qml/JsonWindow.qml" line="29"/>
        <location filename="../qml/JsonWindow.qml" line="29"/>
        <source>JSON 工具</source>
        <translation>JSON-инструмент</translation>
    </message>
    <message>
        <location filename="../qml/JsonWindow.qml" line="34"/>
        <source>已复制格式化的 JSON</source>
        <translation>Скопирован отформатированный JSON</translation>
    </message>
    <message>
        <location filename="../qml/JsonWindow.qml" line="35"/>
        <source>已复制压缩的 JSON</source>
        <translation>Скопирован минифицированный JSON</translation>
    </message>
    <message>
        <location filename="../qml/JsonWindow.qml" line="36"/>
        <source>已复制转义后的 JSON</source>
        <translation>Скопирован экранированный JSON</translation>
    </message>
    <message>
        <location filename="../qml/JsonWindow.qml" line="37"/>
        <source>已复制键名</source>
        <translation>Скопировано имя</translation>
    </message>
    <message>
        <location filename="../qml/JsonWindow.qml" line="38"/>
        <source>已复制路径</source>
        <translation>Скопирован путь</translation>
    </message>
    <message>
        <location filename="../qml/JsonWindow.qml" line="39"/>
        <source>已复制值</source>
        <translation>Скопировано значение</translation>
    </message>
    <message>
        <location filename="../qml/JsonWindow.qml" line="185"/>
        <source>Ctrl+V 粘贴 · Ctrl+F 搜索 · ← → 折叠和展开 · Ctrl+C 复制值 · Ctrl+Shift+C 复制路径</source>
        <translation>Ctrl+V — вставить · Ctrl+F — поиск · ← → — свернуть и развернуть · Ctrl+C — скопировать значение · Ctrl+Shift+C — скопировать путь</translation>
    </message>
    <message>
        <location filename="../qml/JsonWindow.qml" line="187"/>
        <source>第 %1 行第 %2 列：%3</source>
        <translation>Строка %1, столбец %2: %3</translation>
    </message>
</context>
<context>
    <name>Launcher</name>
    <message>
        <location filename="../Launcher.cpp" line="21"/>
        <source>输入的内容</source>
        <translation>Ввод</translation>
    </message>
    <message>
        <location filename="../Launcher.cpp" line="22"/>
        <source>剪贴板</source>
        <translation>Буфер обмена</translation>
    </message>
    <message>
        <location filename="../Launcher.cpp" line="23"/>
        <source>粘贴的内容</source>
        <translation>Вставленный текст</translation>
    </message>
    <message>
        <location filename="../Launcher.cpp" line="24"/>
        <source>文件</source>
        <translation>Файл</translation>
    </message>
    <message>
        <location filename="../Launcher.cpp" line="59"/>
        <source>打开 JSON 工具</source>
        <translation>Открыть JSON-инструмент</translation>
    </message>
    <message>
        <location filename="../Launcher.cpp" line="60"/>
        <source>剪贴板里没有文字，打开后粘贴或输入 JSON</source>
        <translation>В буфере обмена нет текста; откройте инструмент, затем вставьте или введите JSON</translation>
    </message>
    <message>
        <location filename="../Launcher.cpp" line="60"/>
        <source>在 json 后面粘贴 JSON，或者先复制再输入 json</source>
        <translation>Вставьте JSON после json, либо сначала скопируйте, а затем введите json</translation>
    </message>
    <message>
        <location filename="../Launcher.cpp" line="68"/>
        <source>%1里不是 JSON</source>
        <translation>%1 не содержит JSON</translation>
    </message>
    <message>
        <location filename="../Launcher.cpp" line="68"/>
        <source>Enter 打开 JSON 工具，粘贴或输入 JSON</source>
        <translation>Нажмите Enter, чтобы открыть JSON-инструмент, затем вставьте или введите JSON</translation>
    </message>
    <message>
        <location filename="../Launcher.cpp" line="72"/>
        <source>JSON 有错误：%1</source>
        <translation>Ошибка JSON: %1</translation>
    </message>
    <message>
        <location filename="../Launcher.cpp" line="73"/>
        <source>%1 · 第 %2 行第 %3 列 · Enter 打开窗口查看和修改</source>
        <translation>%1 · Строка %2, столбец %3 · Нажмите Enter, чтобы просмотреть и изменить в окне</translation>
    </message>
    <message>
        <location filename="../Launcher.cpp" line="81"/>
        <source>查看 JSON</source>
        <translation>Посмотреть JSON</translation>
    </message>
    <message>
        <location filename="../Launcher.cpp" line="94"/>
        <source>Tab 缩进</source>
        <translation>Отступ через Tab</translation>
    </message>
    <message numerus="yes">
        <location filename="../Launcher.cpp" line="94"/>
        <source>%n 个空格缩进</source>
        <translation>
            <numerusform>Отступ: %n пробел</numerusform>
            <numerusform>Отступ: %n пробела</numerusform>
            <numerusform>Отступ: %n пробелов</numerusform>
        </translation>
    </message>
    <message>
        <location filename="../Launcher.cpp" line="95"/>
        <source>复制格式化后的 JSON</source>
        <translation>Скопировать отформатированный JSON</translation>
    </message>
    <message numerus="yes">
        <location filename="../Launcher.cpp" line="95"/>
        <source>%n 行</source>
        <translation>
            <numerusform>%n строка</numerusform>
            <numerusform>%n строки</numerusform>
            <numerusform>%n строк</numerusform>
        </translation>
    </message>
    <message>
        <location filename="../Launcher.cpp" line="96"/>
        <source>复制压缩后的 JSON</source>
        <translation>Скопировать минифицированный JSON</translation>
    </message>
    <message>
        <location filename="../Launcher.cpp" line="97"/>
        <source>复制转义后的 JSON</source>
        <translation>Скопировать экранированный JSON</translation>
    </message>
    <message>
        <location filename="../Launcher.cpp" line="97"/>
        <source>放进字符串里用：%1</source>
        <translation>Использовать внутри строки: %1</translation>
    </message>
</context>
<context>
    <name>ws::devtools::JsonTool</name>
    <message>
        <location filename="../JsonTool.cpp" line="92"/>
        <source>只能打开本机的文件</source>
        <translation>Открывать можно только локальные файлы</translation>
    </message>
</context>
</TS>

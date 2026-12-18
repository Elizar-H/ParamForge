#include "core/documentation.h"
#include "core/tooling.h"
#include "core/turning_profile.h"
#include "projects.h"
#include "qualified_arc_cards.h"
#include <QByteArrayView>
#include <QCryptographicHash>
#include <QMap>
#include <QSet>
#include <QXmlStreamWriter>
#include <algorithm>
#include <cmath>
#include <ctime>
#include <miniz.h>
#include <numbers>
#include <stdexcept>
#ifdef Q_OS_WIN
#include <windows.h>
#endif

namespace pf
{
namespace
{
struct Cell
{
    double width;
    QString text = {};
    bool center = false;
    int font = 18;
    QString merge = {};
    bool frame = false, noBorders = false, fit = false;
};
struct Row
{
    double height;
    QVector<Cell> cells;
    bool header = false;
};
struct Table
{
    QVector<Row> rows;
    bool visible = true;
};
struct Page
{
    QString standard, form;
    Table top, card;
};
int mm(double value)
{
    return static_cast<int>(std::round(value * 1440 / 25.4));
}
void row(Table& table, double height, const QVector<Cell>& cells, bool header = false)
{
    double total = 0;
    for (const auto& c : cells)
        total += c.width;
    if (std::abs(total - 286) > .001)
        throw std::runtime_error("Неверная ширина граф карты.");
    table.rows.append({height, cells, header});
}
void columns(Table& table, const QVector<double>& widths, const QStringList& texts, double height = 4.25,
             bool header = true, int font = 14, int fittedColumn = -1)
{
    QVector<Cell> cells;
    for (qsizetype i = 0; i < widths.size(); ++i)
        cells.append({widths[i], texts.value(i), true, font, {}, false, false, i == fittedColumn});
    row(table, height, cells, header);
}
void address(Table& t, const Project& p, const QString& operation = {})
{
    const QStringList labels = {"Разраб.", "Проверил", "Нормировал", "", "Н. контр."};
    const QStringList names = {p.parameters.s("developer"), p.parameters.s("checker"), p.parameters.s("rateSetter"), "",
                               p.parameters.s("normController")};
    for (int i = 0; i < 5; ++i)
    {
        QVector<Cell> cells = {
            {23.4, labels[i], false, 14}, {36.4, names[i], false, 14, {}, false, false, true}, {20.8}, {15.6}};
        const QString merge = (i == 0 || i == 3) ? "restart" : "continue";
        if (i < 3)
            cells.append(QVector<Cell>{{41.6, i == 0 ? p.parameters.s("organization") : QString(), true, 14, merge},
                                       {59.8, i == 0 ? p.parameters.s("drawingNumber") : QString(), true, 16, merge},
                                       {41.6, {}, false, 18, merge},
                                       {46.8, i == 0 ? p.id : QString(), true, 16, merge}});
        else
            cells.append(QVector<Cell>{{145.6, i == 3 ? p.parameters.s("partName") : QString(), true, 20, merge},
                                       {10.4, {}, false, 18, merge},
                                       {10.4, {}, false, 18, merge},
                                       {10.4, {}, false, 18, merge},
                                       {13, i == 3 ? operation : QString(), true, 16, merge}});
        row(t, 4.25, cells, true);
    }
}
Page page(const QString& standard, const QString& form, int index, int count, const Project& p, bool continued = false,
          const QString& operation = {})
{
    Page result;
    result.standard = standard;
    result.form = form;
    result.top.visible = false;
    for (int r = 0; r < 3; ++r)
    {
        QVector<Cell> cells;
        if (r == 1)
            cells = {{18.2, "Взам.", false, 14, {}, true}, {57.2, {}, false, 18, {}, true}};
        else
            cells = {{18.2, r == 0 ? "Дубл." : "Подл.", false, 14, {}, true},
                     {20.8, {}, false, 18, {}, true},
                     {20.8, {}, false, 18, {}, true},
                     {15.6, {}, false, 18, {}, true}};
        cells.append({49.4, {}, false, 18, {}, false, true});
        if (r == 0)
            cells.append({80.6, {}, false, 18, {}, false, true});
        else
            for (auto w : {10.4, 10.4, 23.4, 20.8, 15.6})
                cells.append({w, {}, false, 18, {}, true});
        for (auto w : {10.4, 10.4, 23.4, 20.8, 15.6})
            cells.append({w, {}, false, 18, {}, true});
        row(result.top, 4.25, cells);
    }
    row(result.card, 4.25,
        {{13}, {119.6}, {122.2}, {15.6, QString::number(count), true, 14}, {15.6, QString::number(index), true, 14}},
        true);
    if (continued)
        row(result.card, 12.75,
            {{166.4},
             {59.8, p.parameters.s("drawingNumber"), true, 16},
             {46.8, p.id, true, 16},
             {13, operation, true, 16}},
            true);
    else
        address(result.card, p, operation);
    return result;
}
void bottom(Table& t, const QString& code, const QString& title, int page)
{
    row(t, 8.5, {{23.4, code, true, 22}, {247, title, false, 20}, {15.6, QString::number(page), true, 18}});
}
void val(QXmlStreamWriter& w, const QString& tag, const QString& value)
{
    w.writeEmptyElement("w:" + tag);
    w.writeAttribute("w:val", value);
}
int measureText(QStringView text, int font, int width, int* fit)
{
    if (text.isEmpty())
        return 0;
#ifdef Q_OS_WIN
    // Measure at 1440 units/inch: half-points and cell widths share twip units.
    const auto dc = CreateCompatibleDC(nullptr);
    const auto face = CreateFontW(-font * 10, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, RUSSIAN_CHARSET, OUT_TT_PRECIS,
                                  CLIP_DEFAULT_PRECIS, DEFAULT_QUALITY, DEFAULT_PITCH | FF_ROMAN, L"Times New Roman");
    SIZE size{};
    bool measured = false;
    if (dc && face)
    {
        const auto previous = SelectObject(dc, face);
        measured = GetTextExtentExPointW(dc, reinterpret_cast<LPCWSTR>(text.utf16()), int(text.size()), width, fit,
                                         nullptr, &size);
        SelectObject(dc, previous);
    }
    if (face)
        DeleteObject(face);
    if (dc)
        DeleteDC(dc);
    if (!measured)
        throw std::runtime_error("Не удалось измерить шрифт карты.");
    return size.cx;
#else
    Q_UNUSED(font);
    Q_UNUSED(width);
    Q_UNUSED(fit);
    throw std::runtime_error("Подгонка текста карт поддерживается в Windows.");
#endif
}
int textScale(const QString& text, int font, int width)
{
    const auto measured = measureText(text, font, width, nullptr);
    return measured <= width ? 100 : std::max(1, int(100LL * width / measured));
}
QStringList cardLines(const QString& text, double width)
{
    QStringList lines;
    for (const auto& paragraph : text.split('\n'))
    {
        QStringView remaining(paragraph);
        if (remaining.isEmpty())
            lines.append(QString{});
        while (!remaining.isEmpty())
        {
            int fit = 0;
            measureText(remaining.left(std::min<qsizetype>(remaining.size(), 1024)), 18, mm(width) - 120, &fit);
            qsizetype end = std::max(1, fit);
            if (end < remaining.size())
            {
                qsizetype space = end;
                while (space > 0 && !remaining[space - 1].isSpace())
                    --space;
                if (space > 0)
                    end = space;
                else if (end > 1 && remaining[end - 1].isHighSurrogate())
                    --end;
            }
            lines.append(remaining.left(end).toString());
            remaining = remaining.mid(end);
        }
    }
    return lines;
}
void textRow(Table& table, int& n, const QString& prefix, const QString& text)
{
    bool first = true;
    for (const auto& line : cardLines(text, 273))
    {
        row(table, 8.5,
            {{13, (first ? prefix : QString()) + QString::number(n++).rightJustified(2, '0'), true}, {273, line}});
        first = false;
    }
}
void paragraph(QXmlStreamWriter& w, const QString& text, int font = 18, bool center = false, bool pageBreak = false,
               int scale = 100, bool right = false, int lineHeight = 0)
{
    w.writeStartElement("w:p");
    w.writeStartElement("w:pPr");
    if (pageBreak)
        w.writeEmptyElement("w:pageBreakBefore");
    w.writeEmptyElement("w:spacing");
    w.writeAttribute("w:before", "0");
    w.writeAttribute("w:after", "0");
    w.writeAttribute("w:line", QString::number(lineHeight > 0 ? lineHeight : font * 12));
    w.writeAttribute("w:lineRule", "exact");
    val(w, "jc", right ? "right" : center ? "center" : "left");
    w.writeStartElement("w:rPr");
    val(w, "sz", QString::number(font));
    val(w, "szCs", QString::number(font));
    w.writeEndElement();
    w.writeEndElement();
    w.writeStartElement("w:r");
    w.writeStartElement("w:rPr");
    val(w, "color", "000000");
    val(w, "sz", QString::number(font));
    val(w, "szCs", QString::number(font));
    if (scale < 100)
        val(w, "w", QString::number(scale));
    w.writeEndElement();
    const auto lines = text.split('\n');
    for (qsizetype i = 0; i < lines.size(); ++i)
    {
        if (i)
            w.writeEmptyElement("w:br");
        w.writeStartElement("w:t");
        w.writeAttribute("xml:space", "preserve");
        w.writeCharacters(lines[i]);
        w.writeEndElement();
    }
    w.writeEndElement();
    w.writeEndElement();
}
void table(QXmlStreamWriter& w, const Table& t)
{
    QSet<int> boundarySet{0, 2860};
    for (const auto& r : t.rows)
    {
        int x = 0;
        for (const auto& c : r.cells)
        {
            x += qRound(c.width * 10);
            boundarySet.insert(x);
        }
    }
    QList<int> points = boundarySet.values();
    std::sort(points.begin(), points.end());
    if (points.size() - 1 > 63)
        throw std::runtime_error("Сетка карты превышает 63 столбца Word.");
    QMap<int, int> indices;
    for (int i = 0; i < points.size(); ++i)
        indices[points[i]] = i;
    w.writeStartElement("w:tbl");
    w.writeStartElement("w:tblPr");
    w.writeEmptyElement("w:tblW");
    w.writeAttribute("w:w", "16214");
    w.writeAttribute("w:type", "dxa");
    w.writeEmptyElement("w:tblInd");
    w.writeAttribute("w:w", "0");
    w.writeAttribute("w:type", "dxa");
    w.writeStartElement("w:tblBorders");
    for (const auto& side : {"top", "left", "bottom", "right", "insideH", "insideV"})
    {
        w.writeEmptyElement(QString("w:") + side);
        w.writeAttribute("w:val", t.visible ? "single" : "nil");
        w.writeAttribute("w:sz", QString(side).startsWith("inside") ? "4" : "8");
        w.writeAttribute("w:color", "000000");
    }
    w.writeEndElement();
    w.writeEmptyElement("w:tblLayout");
    w.writeAttribute("w:type", "fixed");
    w.writeStartElement("w:tblCellMar");
    for (const auto& side : {"top", "left", "bottom", "right"})
    {
        w.writeEmptyElement(QString("w:") + side);
        w.writeAttribute("w:w", QString(side) == "left" || QString(side) == "right" ? "45" : "0");
        w.writeAttribute("w:type", "dxa");
    }
    w.writeEndElement();
    w.writeEndElement();
    w.writeStartElement("w:tblGrid");
    for (int i = 1; i < points.size(); ++i)
    {
        w.writeEmptyElement("w:gridCol");
        w.writeAttribute("w:w",
                         QString::number(qRound(points[i] * 16214. / 2860) - qRound(points[i - 1] * 16214. / 2860)));
    }
    w.writeEndElement();
    for (const auto& r : t.rows)
    {
        w.writeStartElement("w:tr");
        w.writeStartElement("w:trPr");
        w.writeEmptyElement("w:cantSplit");
        w.writeEmptyElement("w:trHeight");
        w.writeAttribute("w:val", QString::number(mm(r.height)));
        w.writeAttribute("w:hRule", "exact");
        if (r.header)
            w.writeEmptyElement("w:tblHeader");
        w.writeEndElement();
        int x = 0;
        for (const auto& c : r.cells)
        {
            const int end = x + qRound(c.width * 10);
            w.writeStartElement("w:tc");
            w.writeStartElement("w:tcPr");
            w.writeEmptyElement("w:tcW");
            w.writeAttribute("w:w", QString::number(qRound(end * 16214. / 2860) - qRound(x * 16214. / 2860)));
            w.writeAttribute("w:type", "dxa");
            val(w, "gridSpan", QString::number(indices[end] - indices[x]));
            if (!c.merge.isEmpty())
                val(w, "vMerge", c.merge);
            if (c.frame || c.noBorders)
            {
                w.writeStartElement("w:tcBorders");
                for (const auto& side : {"top", "left", "bottom", "right"})
                {
                    w.writeEmptyElement(QString("w:") + side);
                    w.writeAttribute("w:val", c.frame ? "single" : "nil");
                    w.writeAttribute("w:sz", "4");
                    w.writeAttribute("w:color", "000000");
                }
                w.writeEndElement();
            }
            val(w, "vAlign", "center");
            w.writeEndElement();
            const int fitWidth = mm(c.width) - 110;
            paragraph(w, c.text, c.font, c.center, false, c.fit ? textScale(c.text, c.font, fitWidth) : 100);
            w.writeEndElement();
            x = end;
        }
        w.writeEndElement();
    }
    w.writeEndElement();
}
QByteArray package(const QString& documentId, const QString& revision, const QString& title,
                   const QVector<Page>& pages, bool omitEmptyTop = false)
{
    QByteArray document;
    QXmlStreamWriter w(&document);
    w.writeStartDocument();
    w.writeStartElement("w:document");
    w.writeNamespace("http://schemas.openxmlformats.org/wordprocessingml/2006/main", "w");
    w.writeStartElement("w:body");
    for (qsizetype i = 0; i < pages.size(); ++i)
    {
        const auto& p = pages[i];
        paragraph(w, p.standard + "     Форма " + p.form + " САПР     Ревизия УП " + revision, 14, false,
                  i > 0, 100, true, mm(4.25));
        if (!omitEmptyTop || !p.top.rows.isEmpty())
            table(w, p.top);
        table(w, p.card);
    }
    paragraph(w, "", 2);
    w.writeStartElement("w:sectPr");
    w.writeEmptyElement("w:pgSz");
    w.writeAttribute("w:w", "16838");
    w.writeAttribute("w:h", "11906");
    w.writeAttribute("w:orient", "landscape");
    w.writeEmptyElement("w:pgMar");
    for (const auto& side : {"top", "right", "bottom", "left"})
        w.writeAttribute(QString("w:") + side, "312");
    for (const auto& side : {"header", "footer", "gutter"})
        w.writeAttribute(QString("w:") + side, "0");
    w.writeEndElement();
    w.writeEndElement();
    w.writeEndElement();
    w.writeEndDocument();
    const QByteArray types =
        R"(<?xml version="1.0" encoding="UTF-8"?><Types xmlns="http://schemas.openxmlformats.org/package/2006/content-types"><Default Extension="rels" ContentType="application/vnd.openxmlformats-package.relationships+xml"/><Default Extension="xml" ContentType="application/xml"/><Override PartName="/word/document.xml" ContentType="application/vnd.openxmlformats-officedocument.wordprocessingml.document.main+xml"/><Override PartName="/word/styles.xml" ContentType="application/vnd.openxmlformats-officedocument.wordprocessingml.styles+xml"/><Override PartName="/word/settings.xml" ContentType="application/vnd.openxmlformats-officedocument.wordprocessingml.settings+xml"/><Override PartName="/docProps/core.xml" ContentType="application/vnd.openxmlformats-package.core-properties+xml"/></Types>)";
    const QByteArray rootRels =
        R"(<?xml version="1.0"?><Relationships xmlns="http://schemas.openxmlformats.org/package/2006/relationships"><Relationship Id="rId1" Type="http://schemas.openxmlformats.org/officeDocument/2006/relationships/officeDocument" Target="word/document.xml"/><Relationship Id="rId2" Type="http://schemas.openxmlformats.org/package/2006/relationships/metadata/core-properties" Target="docProps/core.xml"/></Relationships>)";
    const QByteArray docRels =
        R"(<?xml version="1.0"?><Relationships xmlns="http://schemas.openxmlformats.org/package/2006/relationships"><Relationship Id="rId1" Type="http://schemas.openxmlformats.org/officeDocument/2006/relationships/styles" Target="styles.xml"/><Relationship Id="rId2" Type="http://schemas.openxmlformats.org/officeDocument/2006/relationships/settings" Target="settings.xml"/></Relationships>)";
    const QByteArray styles =
        R"(<?xml version="1.0"?><w:styles xmlns:w="http://schemas.openxmlformats.org/wordprocessingml/2006/main"><w:docDefaults><w:rPrDefault><w:rPr><w:rFonts w:ascii="Times New Roman" w:hAnsi="Times New Roman" w:cs="Times New Roman"/><w:color w:val="000000"/><w:sz w:val="18"/><w:lang w:val="ru-RU"/></w:rPr></w:rPrDefault></w:docDefaults><w:style w:type="paragraph" w:styleId="Normal" w:default="1"><w:name w:val="Normal"/><w:pPr><w:spacing w:after="0" w:line="216" w:lineRule="exact"/></w:pPr></w:style></w:styles>)";
    const QByteArray settings =
        R"(<?xml version="1.0"?><w:settings xmlns:w="http://schemas.openxmlformats.org/wordprocessingml/2006/main"><w:compat><w:compatSetting w:name="compatibilityMode" w:uri="http://schemas.microsoft.com/office/word" w:val="15"/></w:compat></w:settings>)";
    QByteArray properties;
    QXmlStreamWriter prop(&properties);
    prop.writeStartDocument();
    prop.writeStartElement("cp:coreProperties");
    prop.writeNamespace("http://schemas.openxmlformats.org/package/2006/metadata/core-properties", "cp");
    prop.writeNamespace("http://purl.org/dc/elements/1.1/", "dc");
    prop.writeTextElement("dc:title", title);
    prop.writeTextElement("dc:creator", "ParamForge");
    prop.writeTextElement("dc:description", "Вариант " + documentId + ". Ревизия УП " + revision);
    prop.writeEndElement();
    prop.writeEndDocument();
    mz_zip_archive zip{};
    if (!mz_zip_writer_init_heap(&zip, 0, 0))
        throw std::runtime_error("Не удалось создать Word-карту.");
    const QVector<std::pair<QByteArray, QByteArray>> entries = {
        {"[Content_Types].xml", types},   {"_rels/.rels", rootRels},       {"word/document.xml", document},
        {"word/styles.xml", styles},      {"word/settings.xml", settings}, {"word/_rels/document.xml.rels", docRels},
        {"docProps/core.xml", properties}};
    std::tm archiveCalendar{};
    archiveCalendar.tm_year = 100;
    archiveCalendar.tm_mday = 1;
    archiveCalendar.tm_isdst = -1;
    MZ_TIME_T archiveDate = std::mktime(&archiveCalendar);
    for (const auto& e : entries)
        if (!mz_zip_writer_add_mem_ex_v2(&zip, e.first.constData(), e.second.constData(),
                                         static_cast<size_t>(e.second.size()), nullptr, 0, MZ_BEST_COMPRESSION, 0, 0,
                                         &archiveDate, nullptr, 0, nullptr, 0))
        {
            mz_zip_writer_end(&zip);
            throw std::runtime_error("Ошибка упаковки Word-карты.");
        }
    void* memory = nullptr;
    size_t size = 0;
    if (!mz_zip_writer_finalize_heap_archive(&zip, &memory, &size))
    {
        mz_zip_writer_end(&zip);
        throw std::runtime_error("Ошибка завершения Word-карты.");
    }
    QByteArray bytes(static_cast<const char*>(memory), static_cast<qsizetype>(size));
    mz_free(memory);
    mz_zip_writer_end(&zip);
    return bytes;
}
bool usesReferenceMaterial(const Parameters& p)
{
    return p.s("material").simplified().compare("Сталь 45", Qt::CaseInsensitive) == 0;
}
QString inspectionTools(const Parameters& p)
{
    const auto low = p.n("flangeDiameter") + p.n("flangeLowerDeviation"),
               high = p.n("flangeDiameter") + p.n("flangeUpperDeviation");
    const int first = static_cast<int>(std::floor(low / 25)) * 25,
              last = std::max(first, (static_cast<int>(std::ceil(high / 25)) - 1) * 25);
    QStringList micrometers, bores;
    for (int start = first; start <= last; start += 25)
        micrometers.append(QString::number(start) + "–" + QString::number(start + 25));
    for (const auto& range : QVector<std::pair<double, double>>{{18, 50}, {50, 100}, {100, 160}, {160, 250}})
    {
        bool required = false;
        for (const auto& d : dimensions())
            if (d.key == "boreDiameter" || d.key == "counterboreDiameter")
            {
                const auto lo = p.n(d.nominal) + p.n(d.lower), hi = p.n(d.nominal) + p.n(d.upper);
                if ((lo < range.second && hi > range.first) || (lo == hi && lo >= range.first && lo <= range.second))
                    required = true;
            }
        if (required)
            bores.append(localized(range.first) + "–" + localized(range.second));
    }
    const auto caliperMaximum =
        std::max(p.n("length") + p.n("lengthUpperDeviation"), p.n("bodyDiameter") + p.n("bodyUpperDeviation"));
    const auto rangeEnd = [](double required) { return required <= 150 ? 150 : required <= 200 ? 200 : 300; };
    const auto depthMaximum = p.n("counterboreDepth") + p.n("counterboreDepthUpperDeviation");
    return "Микрометр " + micrometers.join(" / ") + "; нутромеры " + bores.join(" / ") + "; штангенциркуль 0–" +
           QString::number(rangeEnd(caliperMaximum)) + "; глубиномер 0–" + QString::number(rangeEnd(depthMaximum)) +
           ".";
}
const QVector<double> regimeWidths = {13, 109.2, 18.2, 28.6, 23.4, 13, 15.6, 26, 18.2, 20.8};
QString stockSize(const Parameters& p, double length)
{
    QString section = "Ø" + localized(p.n("stockDiameter"));
    if (p.n("stockBore") > 0)
        section += "/Ø" + localized(p.n("stockBore"));
    return section + " × " + localized(length);
}
CardDocument checkedDocument(const Project& project, const QString& type)
{
    auto doc = cardDocument(project);
    for (const auto& line : doc.rows)
        if (line.card == type && !line.error.isEmpty())
            throw std::runtime_error(
                (type + " " + line.operation + " " + line.label + ": " + line.error).toStdString());
    return doc;
}

// Keep an operation/transition together where it fits. A long user entry may span several sheets.
void appendGroup(QVector<Table>& bodies, const Table& group, int firstCapacity, int nextCapacity)
{
    if (bodies.isEmpty())
        bodies.append(Table{});
    const auto capacity = [&] { return bodies.size() == 1 ? firstCapacity : nextCapacity; };
    const auto remaining = capacity() - bodies.last().rows.size();
    if (!bodies.last().rows.isEmpty() && group.rows.size() > remaining &&
        (group.rows.size() <= nextCapacity || remaining < 3))
        bodies.append(Table{});
    for (const auto& line : group.rows)
    {
        if (bodies.last().rows.size() == capacity())
            bodies.append(Table{});
        bodies.last().rows.append(line);
    }
}
void appendBody(Table& card, const Table& body, int n, int capacity)
{
    for (auto line : body.rows)
    {
        const auto first = line.cells[0].text.left(1);
        line.cells[0].text =
            (first.isEmpty() || !first[0].isLetter() ? QString() : first) + QString::number(n++).rightJustified(2, '0');
        card.rows.append(std::move(line));
    }
    for (auto i = body.rows.size(); i < capacity; ++i)
        textRow(card, n, {}, {});
}
} // namespace
QByteArray routeCard(const Project& project)
{
    const auto model = checkedDocument(project, "МК");
    QVector<Page> pages;
    const auto& p = project.parameters;
    const auto& c = project.calculations;
    const QVector<double> aw = {13, 10.4, 10.4, 10.4, 13, 75.4, 153.4},
                          bw = {13, 119.6, 10.4, 18.2, 10.4, 13, 10.4, 13, 13, 13, 13, 18.2, 20.8};
    QVector<Table> bodies;
    for (const auto& op : project.operations)
    {
        Table card;
        int n = 1;
        const auto program = op.baseCode == "010"   ? &project.programs[0]
                             : op.baseCode == "020" ? &project.programs[1]
                                                : nullptr;
        // Manual names and workplaces can exceed one fixed-height cell.
        // Continue in the same column at normal print size on the next line.
        const bool manual = !op.additionId.isEmpty();
        const auto titles = manual ? cardLines(op.title, aw[5]) : QStringList{op.title};
        for (int i = 0; i < titles.size(); ++i)
            columns(card, aw,
                    {(i ? QString{} : QString("А")) + QString::number(n++).rightJustified(2, '0'),
                     "", "", "", i ? QString{} : op.code, titles[i],
                     program ? "ОК " + op.code + "; УП " + program->name : QString()},
                    8.5, false, 18, manual ? 4 : -1);
        if (!manual || !op.workplace.isEmpty())
        {
            const QString equipment = manual ? op.workplace
                : program ? "Токарный с ЧПУ " +
                                  QString(p.s("controller") == "axioma" ? "AxiOMA Control" : "SINUMERIK 840D sl")
                : op.baseCode == "005" || op.baseCode == "015" ? "Токарный, наладочный режим"
                                                       : "Контрольное место";
            const auto workplaces = manual ? cardLines(equipment, bw[1]) : QStringList{equipment};
            for (int i = 0; i < workplaces.size(); ++i)
                columns(card, bw, {(i ? QString{} : QString("Б")) + QString::number(n++).rightJustified(2, '0'),
                                    workplaces[i]}, 8.5, false, 18);
        }
        for (const auto& line : model.rows)
            if (line.card == "МК" && line.operation == op.code)
            {
                if (manual)
                    for (const auto& step : line.text.split('\n'))
                        textRow(card, n, "О", step);
                else
                    textRow(card, n, "О", line.text);
            }
        if (program)
        {
            QStringList tools;
            for (const auto& t : program->transitions)
            {
                const auto corrector = hasProfile(p) ? t.corrector
                                                     : int(p.n(t.kind == "inner"  ? "boringCorrector"
                                                               : t.kind == "body" ? "bodyCorrector"
                                                                                  : "outerCorrector"));
                const auto label = !t.toolName.isEmpty() ? t.toolName
                                   : t.kind == "inner"   ? boringTool(p).name
                                   : t.kind == "body"    ? bodyToolName(p)
                                                         : turningToolName(p);
                const auto name = t.tool + "/D" + QString::number(corrector) + " " + label;
                if (!tools.contains(name))
                    tools.append(name);
            }
            for (const auto& name : tools)
                textRow(card, n, "Т", name);
        }
        if (!hasProfile(p) && op.baseCode == "030")
            textRow(card, n, "Т", inspectionTools(p));
        appendGroup(bodies, card, 14, 17);
    }
    for (int index = 1; index <= bodies.size(); ++index)
    {
        auto pageData = page("ГОСТ 3.1118-82", index == 1 ? "1" : "1а", index, bodies.size(), project, index > 1);
        auto& card = pageData.card;
        if (index == 1)
        {
            row(card, 8.5,
                {{13, "М01", true},
                 {231.4, (p.n("stockBore") > 0 ? QString("Полый обработанный полуфабрикат / ")
                                               : QString("Круглый пруток / ")) +
                             p.s("material") + (usesReferenceMaterial(p) ? "; ОТ, HB≤197" : "")},
                 {41.6}});
            const QVector<double> widths = {13, 33.8, 10.4, 18.2, 15.6, 18.2, 13, 33.8, 54.6, 15.6, 18.2, 41.6};
            columns(
                card, widths,
                {"", "Код", "ЕВ", "МД", "ЕН", "Н. расх.", "КИМ", "Код загот.", "Профиль и размеры", "КД", "МЗ", ""});
            columns(card, widths,
                    {"М02", "", "", "", "", "", "", "", stockSize(p, c.rawStockLength)},
                    4.25, true, 18);
        }
        columns(card, aw, {"А", "Цех", "Уч.", "РМ", "Опер.", "Код, наименование операции", "Обозначение документа"});
        columns(card, bw,
                {"Б", "Код, наименование оборудования", "СМ", "Проф.", "Р", "УТ", "КР", "КОИД", "ЕН", "ОП", "Кшт.",
                 "Тпз", "Тшт."});
        appendBody(card, bodies[index - 1], index == 1 ? 3 : 1, index == 1 ? 14 : 17);
        bottom(card, "МК", "Маршрутная карта", index);
        pages.append(std::move(pageData));
    }
    return package(project.id, project.ncRevision, "Маршрутная карта", pages);
}
QByteArray technologyCard(const Project& project)
{
    const auto model = checkedDocument(project, "ОК");
    const auto& p = project.parameters;
    const auto profile = hasProfile(p) ? std::optional(profileOf(p)) : std::nullopt;
    QVector<QVector<Table>> sections;
    int total = 0;
    for (const auto& program : project.programs)
    {
        QVector<Table> bodies;
        Table lastTransition;
        for (const auto& line : model.rows)
        {
            if (line.card != "ОК" || line.operation != program.setupId)
                continue;
            Table card;
            int n = 1;
            textRow(card, n, "О", line.additionId.isEmpty() ? line.text : line.label + " — " + line.text);
            if (!line.transition.isEmpty())
            {
                const auto it = std::find_if(program.transitions.cbegin(), program.transitions.cend(),
                                             [&](const auto& item) { return item.id == line.transition; });
                const auto& t = *it;
                const ProfileTool* tool = t.kind == "drill" && profile ? profile->tool(profile->drilling.tool) : nullptr;
                if (profile && !tool)
                    for (const auto& cut : profile->cuts)
                        if (cut.surface == t.surface)
                        {
                            tool = profile->tool(cut.toolFor(t.finishing));
                            break;
                        }
                const auto corrector = profile ? t.corrector
                                               : int(p.n(t.kind == "inner"  ? "boringCorrector"
                                                         : t.kind == "body" ? "bodyCorrector"
                                                                            : "outerCorrector"));
                const auto name = tool                ? tool->name
                                  : t.kind == "inner" ? boringTool(p).name
                                  : t.kind == "body"  ? bodyToolName(p)
                                                      : turningToolName(p);
                QString edge;
                if (tool && tool->drill)
                {
                    const auto diameter = tool->drill->diameter;
                    if (name != drillName(diameter))
                        edge += ", Ø" + localized(diameter);
                    edge += QString(" мм, угол при вершине %1°, рабочая длина %2 мм. Привязка Z по вершине")
                                .arg(localized(tool->drill->angle), localized(tool->reach));
                }
                else
                    edge = ", R" + localized(tool ? tool->noseRadius : .4) + " мм";
                textRow(card, n, "Т",
                        t.tool + "/D" + QString::number(corrector) + " " + name + edge +
                            (tool && tool->grooveWidth > 0 ? ", ширина " + localized(tool->grooveWidth) +
                                                                " мм. Привязка Z по кромке со стороны +Z. "
                                                                "Пластина занимает ширину в сторону −Z"
                                                           : QString()) +
                            ".");
                double stroke = 0;
                for (qsizetype m = 1; m < program.verification.moves.size(); ++m)
                {
                    const auto& a = program.verification.moves[m - 1];
                    const auto& b = program.verification.moves[m];
                    if (!t.blocks.contains(b.line) || a.tool != b.tool)
                        continue;
                    if (b.circle && m >= 2 && a.mode == "G1" && t.blocks.contains(a.line))
                    {
                        // Include the complete axial feed, even when an ID entry
                        // has a short radial alignment between its cylinder and G3.
                        auto first = m - 2;
                        if (b.mode == "G3" && first > 0 && program.verification.moves[first].z == a.z &&
                            t.blocks.contains(program.verification.moves[first].line))
                            --first;
                        stroke = std::max(stroke, std::abs(b.z - program.verification.moves[first].z));
                        continue;
                    }
                    if (b.mode != "G1")
                        continue;
                    if (t.endChamfer)
                    {
                        if (a.z == 0. && b.z < 0.)
                            stroke = std::max(stroke, std::hypot((b.x - a.x) / 2., b.z - a.z));
                    }
                    else
                        stroke = std::max(stroke, t.kind == "face" || t.kind == "groove" ? std::abs(b.x - a.x) / 2
                                                                                         : std::abs(b.z - a.z));
                }
                columns(card, regimeWidths,
                        {"Р" + QString::number(n++), t.id, t.tool.mid(1), localized(t.referenceDiameter),
                         localized(stroke), localized(t.actualMaximumDepth()),
                         QString::number(t.passCount()),
                         localized(t.feed), localized(t.rpm),
                         localized(std::numbers::pi * t.rpm * t.referenceDiameter / 1000, 1)},
                        8.5, false, 18);
                if (t.id == program.transitions.last().id)
                {
                    lastTransition = std::move(card);
                    continue;
                }
            }
            // Keep the closing inspection/deburring instruction with the last cut on a continuation sheet.
            if (!lastTransition.rows.isEmpty())
            {
                if (lastTransition.rows.size() + card.rows.size() <= 17)
                    card.rows = lastTransition.rows + card.rows;
                else
                    appendGroup(bodies, lastTransition, 13, 17);
                lastTransition.rows.clear();
            }
            appendGroup(bodies, card, 13, 17);
        }
        if (!lastTransition.rows.isEmpty())
            appendGroup(bodies, lastTransition, 13, 17);
        total += int(bodies.size());
        sections.append(std::move(bodies));
    }
    QVector<Page> pages;
    for (qsizetype section = 0; section < sections.size(); ++section)
    {
        const auto& program = project.programs[section];
        for (qsizetype index = 0; index < sections[section].size(); ++index)
        {
            const bool continued = index > 0;
            auto data = page("ГОСТ 3.1404-86", continued ? "2а" : "3", pages.size() + 1, total, project, continued,
                             program.setupId);
            auto& card = data.card;
            if (!continued)
            {
                const QVector<double> a = {78, 65, 28.6, 10.4, 18.2, 54.6, 18.2, 13},
                                      b = {78, 65, 18.2, 20.8, 18.2, 20.8, 65};
                columns(
                    card, a,
                    {"Наименование операции", "Материал", "Твердость", "ЕВ", "МД", "Профиль и размеры", "МЗ", "КОИД"});
                const double incomingLength = program.setup.stockFrontZ - program.setup.rearZ;
                const auto blank = program.setup.flipped ? "Полуфабрикат после " + project.programs.first().setupId + ", L=" + localized(incomingLength)
                                                         : stockSize(p, incomingLength);
                columns(card, a,
                        {"Токарная с ЧПУ, установ " + QString::number(section + 1), p.s("material"),
                         usesReferenceMaterial(p) ? "≤197 HB" : "", "", "", blank},
                        4.25, true, 18, 1);
                columns(card, b,
                        {"Оборудование, устройство ЧПУ", "Обозначение программы", "То", "Тв", "Тпз", "Тшт.", "СОЖ"});
                columns(card, b,
                        {p.s("controller") == "axioma" ? "AxiOMA Control" : "SINUMERIK 840D sl", program.fileName, "",
                         "", "", "", "Эмульсия, непрерывно (M8)"},
                        8.5, true, 18);
            }
            columns(card, regimeWidths,
                    {"Р", "", "ПИ", "D или B, мм", "L, мм", "t, мм", "i", "S, мм/об", "n, об/мин", "V, м/мин"});
            appendBody(card, sections[section][index], 1, continued ? 17 : 13);
            bottom(card, "ОК", "Операционная карта " + program.setupId, pages.size() + 1);
            pages.append(std::move(data));
        }
    }
    return package(project.id, project.ncRevision, "Операционные карты " + project.programs.first().setupId + " и " +
                                project.programs.last().setupId, pages);
}

namespace
{
namespace qarc = compute::qualified_job;

QString qualificationDecimal(double value, int digits)
{
    return QString::number(value, 'f', digits).replace('.', ',');
}
QString qualificationPoint(compute::XzTickPoint value)
{
    constexpr auto rate = static_cast<double>(compute::ArcPhysicalTicksPerMillimetre);
    return qualificationDecimal(static_cast<double>(value.z) / rate, 5) + " / " +
           qualificationDecimal(static_cast<double>(value.r) / rate, 5);
}
QString qualificationHash(const std::string& bytes)
{
    const auto digest = QCryptographicHash::hash(QByteArrayView(bytes.data(), qsizetype(bytes.size())),
                                                  QCryptographicHash::Sha256);
    return QString::fromLatin1(digest.toHex());
}

QString qualificationController(compute::XzArcContract controller)
{
    switch (controller)
    {
    case compute::XzArcContract::Axioma67014RelativeIK: return QStringLiteral("AxiOMA Control 6.7.014");
    case compute::XzArcContract::Siemens840Dsl491RelativeIK: return QStringLiteral("SINUMERIK 840D sl 4.91");
    default: throw std::runtime_error("Недопустимый диалект квалификационного комплекта.");
    }
}

QString qualificationMotion(qarc::MotionKind kind, bool anchor)
{
    switch (kind)
    {
    case qarc::MotionKind::Rapid: return anchor ? QStringLiteral("Опора G0") : QStringLiteral("G0");
    case qarc::MotionKind::Line: return QStringLiteral("G1");
    case qarc::MotionKind::CircularCw: return QStringLiteral("G2");
    case qarc::MotionKind::CircularCcw: return QStringLiteral("G3");
    }
    throw std::runtime_error("Неизвестный вид проверенного движения.");
}
QString qualificationPassage(qarc::Passage kind)
{
    switch (kind)
    {
    case qarc::Passage::Park: return QStringLiteral("Парковка");
    case qarc::Passage::Air: return QStringLiteral("Подвод/отвод");
    case qarc::Passage::Cut: return QStringLiteral("Резание");
    }
    throw std::runtime_error("Неизвестная роль проверенного движения.");
}

void qualificationLine(Table& table, const QString& text, int font = 18)
{
    row(table, 8.5, {{286, text, false, font, {}, false, false, true}});
}

struct AnalyticCardContext
{
    const qarc::ArcPlanningInput& setup;
    const QString& partName;
    const QString& material;
};

Page qualificationPage(const QString& form, const QString& name, const qarc::Plan& plan,
                       const AnalyticCardContext* production)
{
    Page data;
    data.standard = production ? QStringLiteral("СТАТИЧЕСКАЯ ПРОВЕРКА") :
                                 QStringLiteral("ОФЛАЙН-КВАЛИФИКАЦИЯ. НЕ ДЛЯ СТАНКА.");
    data.form = form;
    data.top.visible = false;
    qualificationLine(data.card, name, 25);
    if (production)
    {
        qualificationLine(data.card, production->partName +
            (production->material.isEmpty() ? QString{} : QStringLiteral(" | Материал: ") + production->material));
        qualificationLine(data.card, QStringLiteral("Перед запуском проверьте УП на стойке или в симуляторе. Отдельно проверьте фактический зажим и инструмент."), 16);
    }
    else
    {
        qualificationLine(data.card, QStringLiteral("Заявленный испытательный образец (предварительно обточенная заготовка): ") +
                                     QString::fromStdString(plan.qualificationId));
        qualificationLine(data.card, QStringLiteral("Объём проверки: статическое сопоставление обеих УП с заданными движениями. Станок и оснастка не проверены."), 16);
    }
    return data;
}

QString qualificationTool(const qarc::Setup& setup)
{
    return QString("T%1 / D%2").arg(setup.tool).arg(setup.corrector);
}

bool qualificationArc(qarc::MotionKind kind)
{
    return kind == qarc::MotionKind::CircularCw || kind == qarc::MotionKind::CircularCcw;
}
std::array<QByteArray, 2> arcCards(const qarc::Plan& plan, const qarc::Programs& programs,
                                 const qarc::Verification& verified, const AnalyticCardContext* production)
{
    // Both live and test callers must verify both exact raw program bodies
    // before formatting any documentation.
    const auto digestSpelling = [](const std::string& value, std::size_t width, bool upper = false) {
        return value.size() == width && std::ranges::all_of(value, [upper](unsigned char ch) {
            return (ch >= '0' && ch <= '9') || (upper ? ch >= 'A' && ch <= 'F' : ch >= 'a' && ch <= 'f');
        });
    };
    if (!verified || !digestSpelling(programs.revision, 16, true) || !digestSpelling(plan.sourceSha256, 64) ||
        !digestSpelling(plan.evidenceSha256, 64) || plan.qualificationId.empty() || plan.qualificationId.size() > 64 ||
        !std::ranges::all_of(plan.qualificationId, [](unsigned char ch) {
            return (ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'z') || ch == '-' || ch == '.';
        }))
        throw std::runtime_error("Для карт скругления отсутствует проверенный комплект или его идентификатор.");
    for (std::size_t i = 0; i < plan.setups.size(); ++i)
        if (programs.text[i].empty() || plan.setups[i].id != (i == 0 ? "010" : "020") ||
            verified.moves[i].empty() || verified.moves[i] != plan.setups[i].moves ||
            !std::isfinite(verified.cuttingMinutes[i]) || verified.cuttingMinutes[i] <= 0.)
            throw std::runtime_error("Для карты скругления не подтверждены движения и время прохода.");

    const auto id = QString::fromStdString(plan.qualificationId);
    const auto revision = QString::fromStdString(programs.revision);
    const auto controller = qualificationController(plan.controller);
    const QStringList programDigests{qualificationHash(programs.text[0]), qualificationHash(programs.text[1])};
    const auto routeName = production ? QStringLiteral("Маршрутная карта") :
                                       QStringLiteral("Маршрутная карта испытательного образца");
    auto route = qualificationPage(production ? QStringLiteral("МК") : QStringLiteral("МК-КВ"), routeName, plan, production);
    if (production)
    {
        const auto& stock = production->setup.stock;
        qualificationLine(route.card, QStringLiteral("Предварительно обточенная заготовка. Припуск по галтели %1 мм, по заднему торцу %2 мм.")
            .arg(localized(double(stock.normalAllowance) / compute::ArcPhysicalTicksPerMillimetre, 5),
                 localized(double(stock.rearTail) / compute::ArcPhysicalTicksPerMillimetre, 5)), 16);
        qualificationLine(route.card, QStringLiteral("010: чистовая обработка галтели. Вручную отделить и перевернуть. 020: чистовое торцевание."), 16);
        if (production->setup.traversal == qarc::ArcTraversal::ShoulderToCylinder)
            qualificationLine(route.card, QStringLiteral("010: проход от уступа. Для резца заявлена подача в обе стороны."), 16);
        qualificationLine(route.card, QStringLiteral("Ревизия УП: ") + revision, 16);
    }
    else
    {
        qualificationLine(route.card, QStringLiteral("SHA-256 исходного STEP: ") + QString::fromStdString(plan.sourceSha256));
        qualificationLine(route.card, QStringLiteral("SHA-256 квалификационного свидетельства: ") + QString::fromStdString(plan.evidenceSha256));
    }
    const QVector<double> routeWidths{22,33,64,43,30,31,31,32};
    columns(route.card, routeWidths,
            {"Установ", "Переход", "Диалект УП", "Инструмент", "n, об/мин", production ? "Раб. ходов" : "Рез. ходов",
             "Дуг", production ? "t раб., мин" : "t рез., мин"}, 8.5);
    for (std::size_t i = 0; i < plan.setups.size(); ++i)
    {
        const auto& setup = plan.setups[i];
        const auto& moves = verified.moves[i];
        const auto cuts = std::ranges::count_if(moves, [](const qarc::Intent& m) { return m.passage == qarc::Passage::Cut; });
        const auto arcs = std::ranges::count_if(moves, [](const qarc::Intent& m) { return qualificationArc(m.kind); });
        columns(route.card, routeWidths,
                {QString::fromStdString(setup.id), QString::fromStdString(setup.transition), controller, qualificationTool(setup),
                 QString::number(setup.rpm), QString::number(qlonglong(cuts)), QString::number(qlonglong(arcs)),
                 qualificationDecimal(verified.cuttingMinutes[i], 6)}, 8.5, false, 18);
    }
    if (!production)
        for (std::size_t i = 0; i < plan.setups.size(); ++i)
            qualificationLine(route.card, QStringLiteral("УП %1, SHA-256: %2")
                .arg(QString::fromStdString(plan.setups[i].id), programDigests[qsizetype(i)]));
    qualificationLine(route.card, production ? QStringLiteral("Время рабочих проходов рассчитано при заданных подаче и оборотах. Это не время цикла.") :
        QStringLiteral("Время резания рассчитано только по проверенным участкам, не является нормой времени."), 16);
    bottom(route.card, QStringLiteral("МК"), production ? routeName : QStringLiteral("Маршрутная карта. Только для испытания"), 1);

    constexpr std::size_t perPage = 11;
    const QVector<double> moveWidths{13,31,26,56,56,50,24,30};
    QVector<Page> operations;
    for (std::size_t i = 0; i < plan.setups.size(); ++i)
    {
        const auto& setup = plan.setups[i];
        const auto& moves = verified.moves[i];
        const auto setupName = QString::fromStdString(setup.id);
        for (std::size_t begin = 0; begin < moves.size(); begin += perPage)
        {
            auto data = qualificationPage(production ? QStringLiteral("ОК") : QStringLiteral("ОК-КВ"),
                                          QStringLiteral("Операционная карта. Установ ") + setupName, plan, production);
            qualificationLine(data.card, (production ? QStringLiteral("Переход %1 | %2 | %3 | %4 об/мин | время рабочего прохода %5 мин")
                                                      : QStringLiteral("Переход %1 | %2 | %3 | %4 об/мин | время резания %5 мин"))
                .arg(QString::fromStdString(setup.transition), controller, qualificationTool(setup), QString::number(setup.rpm),
                     qualificationDecimal(verified.cuttingMinutes[i], 6)));
            if (production)
            {
                const auto& e = i == 0 ? production->setup.front : production->setup.rear;
                const auto physical = [](std::int64_t ticks) {
                    return localized(double(ticks) / compute::ArcPhysicalTicksPerMillimetre, 5);
                };
                qualificationLine(data.card, QStringLiteral("Ноль Z на целевом торце. Зажим Ø%1 мм, длина %2 мм, передняя плоскость кулачков Z%3.")
                    .arg(physical(2 * e.gripRadius), physical(e.gripLength), physical(e.jawFrontZ)), 16);
                qualificationLine(data.card, QStringLiteral("Резец %1; радиус вершины %2 мм. Ревизия УП %3.")
                    .arg(QString::fromStdString(e.tool.installationId), physical(e.tool.noseRadius), revision), 16);
            }
            else
            {
                qualificationLine(data.card, QStringLiteral("УП %1, SHA-256: %2").arg(setupName, programDigests[qsizetype(i)]), 16);
                qualificationLine(data.card, QStringLiteral("SHA-256 исходного STEP: ") + QString::fromStdString(plan.sourceSha256), 16);
                qualificationLine(data.card, QStringLiteral("SHA-256 квалификационного свидетельства: ") +
                                  QString::fromStdString(plan.evidenceSha256), 16);
            }
            qualificationLine(data.card, QStringLiteral("Z и R показаны в мм для точки инструмента. R обозначает радиус, а не X в тексте УП."), 16);
            columns(data.card, moveWidths,
                    {production ? "Кадр" : "№", "Движение", "Участок", "Из (Z / R), мм", "В (Z / R), мм",
                     "Центр (Z / R), мм", production ? "F, мм/об" : "S, мм/об", "n, об/мин"}, 8.5);
            for (std::size_t j = begin; j < std::min(begin + perPage, moves.size()); ++j)
            {
                const auto& m = moves[j];
                columns(data.card, moveWidths,
                        {production ? QString::number(verified.frames[i][j].blockNumber) : QString::number(qulonglong(j + 1)),
                         qualificationMotion(m.kind, j == 0), qualificationPassage(m.passage),
                         qualificationPoint(m.from), qualificationPoint(m.to), qualificationArc(m.kind) ? qualificationPoint(m.center) : QString(),
                         m.feedQTicks > 0 ? qualificationDecimal(static_cast<double>(m.feedQTicks) /
                                                                 static_cast<double>(compute::ArcWireTicksPerMillimetre), 4) : QString(),
                         m.passage == qarc::Passage::Cut ? QString::number(setup.rpm) : QString()}, 8.5, false, 18);
            }
            bottom(data.card, QStringLiteral("ОК"), QStringLiteral("Операционная карта. Установ ") + setupName,
                   static_cast<int>(operations.size() + 1));
            operations.append(std::move(data));
        }
    }
    return {package(id, revision, production ? QStringLiteral("Маршрутная карта") :
                                              QStringLiteral("Маршрутная карта. Офлайн-квалификация"), {route}, true),
            package(id, revision, production ? QStringLiteral("Операционная карта") :
                                              QStringLiteral("Операционная карта. Офлайн-квалификация"), operations, true)};
}
} // namespace

std::array<QByteArray, 2> analyticMachiningCards(
    const compute::qualified_job::Plan& plan, const compute::qualified_job::Programs& programs,
    const compute::qualified_job::Verification& verified, const compute::qualified_job::ArcPlanningInput& setup,
    const QString& partName, const QString& material)
{
    for (std::size_t i = 0; i < plan.setups.size(); ++i)
        if (verified.frames[i].size() != verified.moves[i].size())
            throw std::runtime_error("В проверенных УП отсутствуют номера кадров.");
    const AnalyticCardContext production{setup, partName, material};
    return arcCards(plan, programs, verified, &production);
}

#ifdef PARAMFORGE_OFFLINE_QUALIFICATION_TESTS
std::array<QByteArray, 2> qualificationCards(const compute::qualified_job::Plan& plan, const compute::qualified_job::Programs& programs,
                                            const compute::qualified_job::Verification& verified)
{
    return arcCards(plan, programs, verified, nullptr);
}
#endif
} // namespace pf

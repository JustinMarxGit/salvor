// SPDX-License-Identifier: GPL-3.0-or-later
// PhotoRec's file formats in Salvor's categories (Deep scan → File types). The engine
// lists the formats (list_formats); resources/format-categories.json, made from
// docs/format-categories.yaml by tools/make_format_categories.py, says where each
// belongs. A format is found by its extension and description: several share an
// extension (sit is both a Mikron image and a StuffIt archive).
#pragma once

#include <QByteArray>
#include <QJsonArray>
#include <QVariantList>

namespace FormatCatalog {

// [{id, title}] in the order the app shows them.
QVariantList categories(const QByteArray &catalog);
// The engine's formats, each with "categories" added; one the catalog doesn't know
// (a newer engine, say) goes under "other".
QVariantList annotate(const QJsonArray &formats, const QByteArray &catalog);

// The catalog built into the app.
QByteArray builtIn();

} // namespace FormatCatalog

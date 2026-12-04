// SPDX-License-Identifier: LGPL-2.1-or-later

/****************************************************************************
 *                                                                          *
 *   Copyright (c) 2026 Caio Venâncio <caio.venancio784@gmail.com>          *
 *                                                                          *
 *   This file is part of FreeCAD.                                          *
 *                                                                          *
 *   FreeCAD is free software: you can redistribute it and/or modify it     *
 *   under the terms of the GNU Lesser General Public License as            *
 *   published by the Free Software Foundation, either version 2.1 of the   *
 *   License, or (at your option) any later version.                        *
 *                                                                          *
 *   FreeCAD is distributed in the hope that it will be useful, but         *
 *   WITHOUT ANY WARRANTY; without even the implied warranty of             *
 *   MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the GNU       *
 *   Lesser General Public License for more details.                        *
 *                                                                          *
 *   You should have received a copy of the GNU Lesser General Public       *
 *   License along with FreeCAD. If not, see                                *
 *   <https://www.gnu.org/licenses/>.                                       *
 *                                                                          *
 ***************************************************************************/

#include <algorithm>
#include <cctype>
#include <iterator>
#include <cmath>
#include <iomanip>
#include <limits>
#include <sstream>
#include <stdexcept>
#include <map>
#include <vector>

#include <QObject>

#include <TopoDS.hxx>
#include <TopoDS_Wire.hxx>
#include <BRepBuilderAPI_Copy.hxx>
#include <BRepTools_WireExplorer.hxx>
#include <BRepAdaptor_Curve.hxx>
#include <Precision.hxx>

#include <App/VarSet.h>
#include "App/Document.h"
#include <Mod/Part/App/TopoShape.h>
#include <Mod/Part/App/Part2DObject.h>
#include <Base/Console.h>
#include <Mod/Spreadsheet/App/Sheet.h>

#include "ThreadManager.h"

using namespace PartDesign;

namespace
{
constexpr double minorDiameterFuseOverlap = 0.01;

const std::vector<std::string>& ansiPipeThreadIds()
{
    static const std::vector<std::string> ids {"NPT", "NPSC", "NPTR", "NPSM", "NPSL"};
    return ids;
}

bool isAnsiPipeThread(const std::string& threadType)
{
    const auto& ids = ansiPipeThreadIds();
    return std::find(ids.begin(), ids.end(), threadType) != ids.end();
}

bool isUnifiedThread(const std::string& threadType, bool includeRType = true)
{
    if (threadType == "UNC" || threadType == "UNF" || threadType == "UNEF") {
        return true;
    }
    return includeRType
        && (threadType == "UNRC" || threadType == "UNRF" || threadType == "UNREF");
}

bool usesNominalSizeLabels(const std::string& threadType)
{
    return isUnifiedThread(threadType) || isAnsiPipeThread(threadType)
        || ThreadManager::isWhitworthThread(threadType);
}

enum class ThreadTypeSelector
{
    Style,
    PitchSeries
};

struct ThreadTypeGroup
{
    std::vector<std::string> ids;
    ThreadTypeSelector selector;
};

const ThreadTypeGroup* findThreadTypeGroup(const std::string& id, ThreadTypeSelector selector)
{
    static const std::vector<ThreadTypeGroup> groups {
        {ansiPipeThreadIds(), ThreadTypeSelector::Style},
        {{"ISOMetricProfile", "ISOMetricFineProfile"}, ThreadTypeSelector::PitchSeries},
        {{"UNC", "UNF", "UNEF"}, ThreadTypeSelector::PitchSeries},
        {{"BSW", "BSF", "WhitS"}, ThreadTypeSelector::PitchSeries},
    };
    for (const auto& group : groups) {
        if (group.selector == selector
            && std::find(group.ids.begin(), group.ids.end(), id) != group.ids.end()) {
            return &group;
        }
    }
    return nullptr;
}

const ThreadDefinition& checkedThreadDefinition(
    const std::vector<ThreadDefinition>& definitions,
    int threadType
)
{
    if (threadType < 0 || static_cast<size_t>(threadType) >= definitions.size()) {
        throw Base::IndexError(QT_TRANSLATE_NOOP("Exception", "Thread type out of range"));
    }
    return definitions[threadType];
}

bool isTruncationOffered(const ThreadDefinition& definition)
{
    return definition.truncatedDefault.has_value()
        && definition.truncatedProfile.status == ThreadDefinition::ProfileStatus::Valid
        && !definition.truncatedProfile.wire.isNull();
}

bool designatesTruncation(const std::string& threadType)
{
    return ThreadManager::isWhitworthThread(threadType) && threadType != "BSP";
}

double truncationDiameterOffset(const ThreadDefinition& definition, double pitch)
{
    return isTruncationOffered(definition) ? -2.0 * definition.truncatedProfile.maxX * pitch : 0.0;
}

bool rowMatchesSeries(
    const ThreadDefinition& definition,
    size_t row,
    const std::string& series
)
{
    if (series.empty()) {
        return true;
    }
    return row < definition.series.size() && definition.series[row] == series;
}

std::string formatTrimmedDecimal(double value, int maxDecimals)
{
    std::ostringstream oss;
    oss << std::fixed << std::setprecision(maxDecimals) << value;
    std::string text = oss.str();
    if (text.find('.') != std::string::npos) {
        text.erase(text.find_last_not_of('0') + 1);
        if (text.back() == '.') {
            text.pop_back();
        }
    }
    return text;
}

std::string formatMixedFraction(double inches)
{
    constexpr long denominator = 64;
    const long total = std::lround(inches * denominator);
    const long whole = total / denominator;
    long numerator = total % denominator;
    if (numerator == 0) {
        return std::to_string(whole);
    }
    long reducedDenominator = denominator;
    const long divisor = std::gcd(numerator, reducedDenominator);
    numerator /= divisor;
    reducedDenominator /= divisor;
    const std::string fraction = std::to_string(numerator) + "/" + std::to_string(reducedDenominator);
    return whole > 0 ? std::to_string(whole) + " " + fraction : fraction;
}

double fractionalSizeStep(double inches)
{
    constexpr double tolerance = 1e-9;
    if (inches <= 1.5 + tolerance) {
        return 1.0 / 32.0;
    }
    if (inches <= 6.0 + tolerance) {
        return 1.0 / 16.0;
    }
    return 1.0 / 8.0;
}

double parseThreadValue(const std::string& value)
{
    try {
        const double number = std::stod(value);
        if (std::isfinite(number)) {
            return number;
        }
    }
    catch (const std::invalid_argument&) {
    }
    catch (const std::out_of_range&) {
    }
    throw Base::ValueError(
        QT_TRANSLATE_NOOP("Exception", "Thread error: Invalid numeric value in thread definition")
    );
}
}  // namespace

bool ThreadManager::isWhitworthThread(const std::string& threadType)
{
    return threadType == "BSP" || threadType == "BSW" || threadType == "BSF"
        || threadType == "WhitS" || threadType == "WhitSDecimal";
}

const ThreadDefinition::Profile* ThreadManager::selectThreadProfile(
    const ThreadDefinition& definition,
    bool isInternalThread,
    bool truncated
)
{
    using ProfileStatus = ThreadDefinition::ProfileStatus;
    if (!isInternalThread && truncated && isTruncationOffered(definition)) {
        return &definition.truncatedProfile;
    }
    if (!isInternalThread && definition.externalProfile.status == ProfileStatus::Valid
        && !definition.externalProfile.wire.isNull()) {
        return &definition.externalProfile;
    }
    if (definition.profile.status == ProfileStatus::Valid && !definition.profile.wire.isNull()) {
        return &definition.profile;
    }
    return nullptr;
}

// ISO 965-1:2013 ISO general purpose metric screw threads - Tolerances - Part 1
// Table 1 - Fundamentral deviations for internal threads ...
// reproduced in: https://www.accu.co.uk/en/p/134-iso-metric-thread-tolerances [retrieved: 2021-01-11]
const double ThreadManager::ThreadClass_ISOmetric_data[ThreadClass_ISOmetric_data_size_utils][2] = {
    {0.2, 0.017},  {0.25, 0.018}, {0.3, 0.018},  {0.35, 0.019}, {0.4, 0.019},
    {0.45, 0.020}, {0.5, 0.020},  {0.6, 0.021},  {0.7, 0.022},  {0.75, 0.022},
    {0.8, 0.024},  {1.0, 0.026},  {1.25, 0.028}, {1.5, 0.032},  {1.75, 0.034},
    {2.0, 0.038},  {2.5, 0.042},  {3.0, 0.048},  {3.5, 0.053},  {4.0, 0.060},
    {4.5, 0.063},  {5.0, 0.071},  {5.5, 0.075},  {6.0, 0.080},  {8.0, 0.100}
};

const char* ThreadManager::ThreadTypeEnums[] = {
    "None",
    "ISOMetricProfile",
    "ISOMetricFineProfile",
    "UNC",
    "UNF",
    "UNEF",
    "NPT",
    "BSP",
    "BSW",
    "BSF",
    "ISOTyre",
    "NPSM",
    "NPSL",
    "NPTR",
    "NPSC",
    "UNRC",
    "UNRF",
    "UNREF",
    "WhitS",
    "WhitSDecimal",
    nullptr
};

const char* ThreadManager::ThreadTypeNameEnums[] = {
    "None",
    "ISO metric regular",
    "ISO metric fine",
    "UTS coarse",
    "UTS fine",
    "UTS extra fine",
    "ANSI pipes",
    "ISO/BSP pipes",
    "BSW whitworth",
    "BSF whitworth fine",
    "ISO tyre valves",
    nullptr
};

int ThreadManager::threadTypeFromId(const std::string& id)
{
    const auto begin = std::begin(ThreadManager::ThreadTypeEnums);
    const auto end = std::end(ThreadManager::ThreadTypeEnums) - 1;
    const auto found = std::find(begin, end, id);
    return found == end ? 0 : static_cast<int>(found - begin);
}

std::vector<std::string> ThreadManager::getThreadTypeEnums() const
{
    std::vector<std::string> result;

    for (const auto& definition : definitions) {
        result.push_back(definition.id);
    }

    return result;
}

std::vector<std::string> ThreadManager::getThreadTypeNameEnums() const
{
    std::vector<std::string> result;

    for (const auto& definition : definitions) {
        result.push_back(definition.name);
    }

    return result;
}

std::vector<double> ThreadManager::getThreadDiameterValues(const int threadType) const
{
    const auto& definition = checkedThreadDefinition(definitions, threadType);
    std::set<double> uniqueDiameters;
    const size_t rowCount = std::min(definition.sizes.size(), definition.pitches.size());
    for (size_t row = 0; row < rowCount; ++row) {
        parseThreadValue(definition.pitches[row]);
        uniqueDiameters.insert(parseThreadValue(definition.sizes[row]));
    }
    if (uniqueDiameters.empty()) {
        return {6.0};
    }

    return {uniqueDiameters.begin(), uniqueDiameters.end()};
}

std::vector<std::string> ThreadManager::getThreadDiameterLabels(const int threadType) const
{
    const auto& definition = checkedThreadDefinition(definitions, threadType);
    const std::vector<double> diameters = getThreadDiameterValues(threadType);
    const bool nominalLabels = usesNominalSizeLabels(definition.id);
    const size_t rowCount = std::min(definition.sizes.size(), definition.pitches.size());

    std::vector<std::string> labels;
    labels.reserve(diameters.size());

    for (double diameter : diameters) {
        std::string label;
        if (nominalLabels) {
            for (size_t row = 0; row < rowCount && row < definition.designations.size(); ++row) {
                if (parseThreadValue(definition.sizes[row]) == diameter) {
                    label = definition.designations[row];
                    break;
                }
            }
        }
        if (label.empty()) {
            std::ostringstream oss;
            oss << std::noshowpoint << diameter << " mm";
            label = oss.str();
        }
        labels.push_back(std::move(label));
    }
    return labels;
}


std::vector<std::string> ThreadManager::getThreadMinorDiameters(const int threadType)
{
    const auto& definition = checkedThreadDefinition(definitions, threadType);
    std::set<double> uniqueMinorDiameters;
    const size_t rowCount = std::min(definition.sizes.size(), definition.pitches.size());
    for (size_t row = 0; row < rowCount; ++row) {
        uniqueMinorDiameters.insert(getMinorDiameterForRow(definition, row, false));
    }

    if (uniqueMinorDiameters.empty()) {
        return {"6.0 mm"};
    }

    std::vector<std::string> designations;
    designations.reserve(uniqueMinorDiameters.size());

    for (double diameter : uniqueMinorDiameters) {
        std::ostringstream oss;
        oss << std::noshowpoint << diameter << " mm";
        designations.push_back(oss.str());
    }

    return designations;
}

std::optional<double> ThreadManager::estimateKnownMinorDiameter(
    const std::string& threadDefinitionId,
    double majorDiameter,
    double pitch
) const
{
    const double majorRadius = majorDiameter / 2.0;
    double rootRadius;

    if (isWhitworthThread(threadDefinitionId)) {
        const double triangleHeight = 0.960491 * pitch;
        rootRadius = majorRadius - (2.0 * triangleHeight / 3.0);
    }
    else if (
        threadDefinitionId == "ISOMetricProfile" || threadDefinitionId == "ISOMetricFineProfile"
        || isUnifiedThread(threadDefinitionId, false) || isAnsiPipeThread(threadDefinitionId)
        || threadDefinitionId == "ISOTyre"
    ) {
        const double triangleHeight = std::sqrt(3.0) / 2.0 * pitch;
        const double profileHeight = 5.0 * triangleHeight / 8.0;
        rootRadius = majorRadius - profileHeight;
    }
    else if (isUnifiedThread(threadDefinitionId)) {
        rootRadius = majorRadius - 0.59539247 * pitch;
    }
    else {
        return std::nullopt;
    }

    return 2.0 * rootRadius;
}

ThreadManager::ResolvedThreadSelection ThreadManager::resolveThreadSelection(
    int threadType,
    int sizeIndex,
    int pitchIndex,
    const std::string& series,
    const CustomThreadValues& custom
) const
{
    const auto& definition = checkedThreadDefinition(definitions, threadType);

    const auto isPositive = [](const std::optional<double>& value) {
        return value && std::isfinite(*value) && *value > 0.0;
    };
    if ((custom.pitch && !isPositive(custom.pitch)) || (custom.size && !isPositive(custom.size))) {
        throw Base::ValueError(QT_TRANSLATE_NOOP(
            "Exception",
            "Thread error: Custom thread size and pitch must be finite and greater than zero"
        ));
    }
    if (custom.size) {
        if (!custom.pitch) {
            throw Base::ValueError(QT_TRANSLATE_NOOP(
                "Exception",
                "Thread error: A custom thread size requires a custom pitch"
            ));
        }
        return {&definition, std::nullopt, *custom.size, *custom.pitch, true};
    }

    const std::vector<double> diameters = getThreadDiameterValues(threadType);
    if (sizeIndex < 0 || static_cast<size_t>(sizeIndex) >= diameters.size()) {
        throw Base::IndexError(QT_TRANSLATE_NOOP("Exception", "Thread size out of range"));
    }
    const double selectedDiameter = diameters[sizeIndex];
    const size_t rowCount = std::min(definition.sizes.size(), definition.pitches.size());

    if (custom.pitch) {
        for (size_t row = 0; row < rowCount; ++row) {
            if (std::abs(parseThreadValue(definition.sizes[row]) - selectedDiameter)
                < threadDefinitionTolerance) {
                return {&definition, row, selectedDiameter, *custom.pitch, true};
            }
        }
        throw Base::ValueError(
            QT_TRANSLATE_NOOP("Exception", "Selected thread size and pitch were not found")
        );
    }

    const auto pitchRows = getThreadPitchRows(threadType, sizeIndex, series);
    if (pitchIndex < 0 || static_cast<size_t>(pitchIndex) >= pitchRows.size()) {
        throw Base::IndexError(QT_TRANSLATE_NOOP("Exception", "Thread pitch out of range"));
    }

    const auto& [selectedPitch, selectedRow] = pitchRows[pitchIndex];
    return {&definition, selectedRow, selectedDiameter, selectedPitch};
}

double ThreadManager::getMinorDiameterForRow(
    const ThreadDefinition& definition,
    size_t row,
    bool preferExternalProfile
) const
{
    if (row >= definition.sizes.size() || row >= definition.pitches.size()) {
        throw Base::IndexError(QT_TRANSLATE_NOOP("Exception", "Thread definition row out of range"));
    }

    if (row < definition.minorDiameters.size() && !definition.minorDiameters[row].empty()) {
        try {
            const double value = std::abs(parseThreadValue(definition.minorDiameters[row]));
            const double majorDiameter = parseThreadValue(definition.sizes[row]);
            if (value <= Precision::Confusion() || value >= majorDiameter) {
                throw Base::ValueError(
                    "Thread definition '" + definition.id + "' contains an invalid minor diameter"
                );
            }
            return value;
        }
        catch (const Base::ValueError&) {
            throw;
        }
        catch (const std::exception&) {
            throw Base::ValueError(
                "Thread definition '" + definition.id + "' contains an invalid minor diameter"
            );
        }
    }

    const double majorDiameter = parseThreadValue(definition.sizes[row]);
    const double pitch = parseThreadValue(definition.pitches[row]);
    if (majorDiameter <= Precision::Confusion() || pitch <= Precision::Confusion()) {
        throw Base::ValueError(
            "Thread definition '" + definition.id
            + "' must contain positive major diameter and pitch values"
        );
    }

    return computeMinorDiameter(definition, majorDiameter, pitch, preferExternalProfile);
}

double ThreadManager::computeMinorDiameter(
    const ThreadDefinition& definition,
    double majorDiameter,
    double pitch,
    bool preferExternalProfile
) const
{
    std::optional<double> minorDiameter
        = estimateKnownMinorDiameter(definition.id, majorDiameter, pitch);

    if (!minorDiameter) {
        const ThreadDefinition::Profile* profile
            = ThreadManager::selectThreadProfile(definition, !preferExternalProfile, false);

        if (!profile) {
            throw Base::ValueError(
                "Thread definition '" + definition.id
                + "' has no minor diameter, known family formula, or valid thread profile"
            );
        }

        const double profileDepth = (profile->maxX - profile->minX) * pitch;
        minorDiameter = majorDiameter - 2.0 * profileDepth;
    }

    if (*minorDiameter <= Precision::Confusion()) {
        throw Base::ValueError(QT_TRANSLATE_NOOP(
            "Exception",
            "Thread error: The pitch is too large for the thread size"
        ));
    }

    *minorDiameter += minorDiameterFuseOverlap;
    if (*minorDiameter <= Precision::Confusion() || *minorDiameter >= majorDiameter) {
        throw Base::ValueError(
            "Thread definition '" + definition.id + "' produces an invalid minor diameter"
        );
    }

    return *minorDiameter;
}

double ThreadManager::getMinorDiameterForSelection(
    const ResolvedThreadSelection& selection,
    bool preferExternalProfile
) const
{
    if (selection.row && !selection.customPitch) {
        return getMinorDiameterForRow(*selection.definition, *selection.row, preferExternalProfile);
    }
    const ThreadDefinition& definition = *selection.definition;
    const size_t rowCount = std::min(definition.sizes.size(), definition.pitches.size());
    for (size_t row = 0; row < rowCount; ++row) {
        if (std::abs(parseThreadValue(definition.sizes[row]) - selection.majorDiameter)
                < threadDefinitionTolerance
            && std::abs(parseThreadValue(definition.pitches[row]) - selection.pitch)
                < threadDefinitionTolerance) {
            return getMinorDiameterForRow(definition, row, preferExternalProfile);
        }
    }
    return computeMinorDiameter(
        *selection.definition,
        selection.majorDiameter,
        selection.pitch,
        preferExternalProfile
    );
}

double ThreadManager::getMinorDiameter(
    const int threadType,
    const int size,
    const int pitch,
    const std::string& series,
    const CustomThreadValues& custom
) const
{
    const ResolvedThreadSelection selection
        = resolveThreadSelection(threadType, size, pitch, series, custom);
    return getMinorDiameterForSelection(selection, true);
}

double ThreadManager::getSupportDiameter(
    const ResolvedThreadSelection& selection,
    const bool isInternalThread,
    const bool truncated
) const
{
    if (!selection.definition) {
        throw Base::ValueError(
            QT_TRANSLATE_NOOP("Exception", "Thread error: No thread definition selected")
        );
    }
    if (!isInternalThread) {
        return selection.majorDiameter;
    }
    const double offset = truncated ? truncationDiameterOffset(*selection.definition, selection.pitch)
                                    : 0.0;
    return getMinorDiameterForSelection(selection, false) + offset;
}

double ThreadManager::getMajorDiameterForMinor(
    const int threadType,
    const double supportDiameter,
    const double pitch,
    const bool truncated
) const
{
    if (!std::isfinite(supportDiameter) || !std::isfinite(pitch) || supportDiameter <= 0.0
        || pitch <= 0.0) {
        throw Base::ValueError(QT_TRANSLATE_NOOP(
            "Exception",
            "Thread error: Custom thread size and pitch must be finite and greater than zero"
        ));
    }
    const auto& definition = checkedThreadDefinition(definitions, threadType);
    const double minorDiameter
        = supportDiameter - (truncated ? truncationDiameterOffset(definition, pitch) : 0.0);
    const size_t rowCount = std::min(definition.sizes.size(), definition.pitches.size());
    for (size_t row = 0; row < rowCount; ++row) {
        if (std::abs(parseThreadValue(definition.pitches[row]) - pitch)
            >= threadDefinitionTolerance) {
            continue;
        }
        try {
            if (std::abs(getMinorDiameterForRow(definition, row, false) - minorDiameter)
                < Precision::Confusion()) {
                return parseThreadValue(definition.sizes[row]);
            }
        }
        catch (const Base::ValueError&) {
        }
    }
    const double reference = minorDiameter + 10.0 * pitch;
    const double depth = reference - computeMinorDiameter(definition, reference, pitch, false);
    return minorDiameter + depth;
}

std::vector<std::pair<double, size_t>> ThreadManager::getThreadPitchRows(
    const int threadType,
    const int threadDiameter,
    const std::string& series
) const
{
    const auto& definition = checkedThreadDefinition(definitions, threadType);
    const auto diameters = getThreadDiameterValues(threadType);
    if (threadDiameter < 0 || static_cast<size_t>(threadDiameter) >= diameters.size()) {
        throw Base::IndexError(QT_TRANSLATE_NOOP("Exception", "Thread size out of range"));
    }
    const double targetDiameter = diameters[threadDiameter];
    const size_t rowCount = std::min(definition.sizes.size(), definition.pitches.size());
    std::vector<std::pair<double, size_t>> rows;
    for (size_t row = 0; row < rowCount; ++row) {
        if (!rowMatchesSeries(definition, row, series)) {
            continue;
        }
        if (std::abs(parseThreadValue(definition.sizes[row]) - targetDiameter)
            < threadDefinitionTolerance) {
            rows.emplace_back(parseThreadValue(definition.pitches[row]), row);
        }
    }
    std::stable_sort(rows.begin(), rows.end(), [](const auto& lhs, const auto& rhs) {
        return lhs.first > rhs.first;
    });
    return rows;
}

std::vector<std::string> ThreadManager::getThreadPitches(
    const int threadType,
    const int threadDiameter,
    const std::string& series
) const
{
    const auto& definition = checkedThreadDefinition(definitions, threadType);
    const bool threadsPerInch = definition.pitchUnit == "tpi";
    std::vector<std::string> pitches;
    for (const auto& [pitch, row] : getThreadPitchRows(threadType, threadDiameter, series)) {
        if (threadsPerInch) {
            pitches.push_back(formatTrimmedDecimal(25.4 / pitch, 3) + " TPI");
        }
        else {
            std::ostringstream oss;
            oss << std::noshowpoint << definition.pitches[row] << " mm";
            pitches.push_back(oss.str());
        }
    }
    if (pitches.empty()) {
        return {"0.0"};
    }
    return pitches;
}

double ThreadManager::getThreadPitch(
    const int threadType,
    const int threadDiameter,
    const int threadPitch,
    const std::string& series,
    const CustomThreadValues& custom
) const
{
    if (custom.pitch) {
        if (!std::isfinite(*custom.pitch) || *custom.pitch <= 0.0) {
            throw Base::ValueError(QT_TRANSLATE_NOOP(
                "Exception",
                "Thread error: Thread pitch must be finite and greater than zero"
            ));
        }
        return *custom.pitch;
    }

    const auto rows = getThreadPitchRows(threadType, threadDiameter, series);
    if (rows.empty() && threadPitch == 0) {
        throw Base::ValueError(QT_TRANSLATE_NOOP(
            "Exception",
            "Thread error: Thread pitch must be finite and greater than zero"
        ));
    }
    if (threadPitch < 0 || static_cast<size_t>(threadPitch) >= rows.size()) {
        return 0.0;
    }

    const double pitch = rows[threadPitch].first;
    if (pitch <= 0.0) {
        throw Base::ValueError(QT_TRANSLATE_NOOP(
            "Exception",
            "Thread error: Thread pitch must be finite and greater than zero"
        ));
    }
    return pitch;
}

std::vector<std::string> ThreadManager::getThreadSeriesForSize(
    const int threadType,
    const int threadDiameter
) const
{
    const auto& definition = checkedThreadDefinition(definitions, threadType);
    const auto diameters = getThreadDiameterValues(threadType);
    if (threadDiameter < 0 || static_cast<size_t>(threadDiameter) >= diameters.size()) {
        throw Base::IndexError(QT_TRANSLATE_NOOP("Exception", "Thread size out of range"));
    }
    const size_t rowCount = std::min(definition.sizes.size(), definition.pitches.size());
    std::vector<std::string> result;
    for (const auto& series : definition.seriesNames) {
        for (size_t row = 0; row < rowCount; ++row) {
            if (!rowMatchesSeries(definition, row, series)) {
                continue;
            }
            if (std::abs(parseThreadValue(definition.sizes[row]) - diameters[threadDiameter])
                < threadDefinitionTolerance) {
                result.push_back(series);
                break;
            }
        }
    }
    return result;
}

std::vector<std::string> ThreadManager::getThreadClasses(const int threadType, const bool isInternal) const
{
    const auto& definition = checkedThreadDefinition(definitions, threadType);
    const auto& clearances = isInternal ? definition.internalClearances
                                        : definition.externalClearances;
    std::vector<std::string> classes {"None"};
    classes.insert(classes.end(), clearances.begin(), clearances.end());
    return classes;
}

const ThreadDefinition* ThreadManager::findThreadDefinition(int threadType) const
{
    if (threadType < 0 || static_cast<size_t>(threadType) >= definitions.size()) {
        return nullptr;
    }
    return &definitions[threadType];
}

const ThreadDefinition* ThreadManager::findSeriesGroupLeader(int threadType) const
{
    const ThreadDefinition* definition = findThreadDefinition(threadType);
    if (!definition) {
        return nullptr;
    }
    const std::vector<int> members = getThreadSeriesGroupMembers(threadType);
    return members.empty() ? definition : &definitions[members.front()];
}

bool ThreadManager::supportsTruncation(const ThreadDefinition& definition)
{
    return isTruncationOffered(definition);
}

std::string ThreadManager::getThreadStandardName(const int threadType) const
{
    const auto& definition = checkedThreadDefinition(definitions, threadType);
    const ThreadDefinition* leader = findSeriesGroupLeader(threadType);
    if (leader && !leader->standard.empty()) {
        return leader->standard;
    }
    return definition.name;
}

int ThreadManager::findRelatedThreadType(
    int threadType,
    ThreadRelationKind kind,
    bool findBase
) const
{
    const ThreadDefinition* definition = findThreadDefinition(threadType);
    if (!definition) {
        return -1;
    }

    const std::string ThreadDefinition::* relationField = kind == ThreadRelationKind::RType
        ? &ThreadDefinition::rTypeOf
        : &ThreadDefinition::decimalOf;
    const std::string& field = definition->*relationField;
    if (findBase ? field.empty() : !field.empty()) {
        return -1;
    }

    for (size_t index = 0; index < definitions.size(); ++index) {
        if (static_cast<int>(index) == threadType) {
            continue;
        }
        const bool matches = findBase
            ? (definitions[index].id == field && (definitions[index].*relationField).empty())
            : (definitions[index].*relationField == definition->id);
        if (matches) {
            return static_cast<int>(index);
        }
    }
    return -1;
}

double ThreadManager::roundCustomThreadSize(const int threadType, const double size) const
{
    if (!std::isfinite(size) || size <= 0.0
        || findRelatedThreadType(threadType, ThreadRelationKind::Decimal, false) < 0) {
        return size;
    }
    const double inches = size / 25.4;
    const double step = fractionalSizeStep(inches);
    const double rounded = std::round(inches / step) * step;
    return rounded > 0.0 ? rounded * 25.4 : step * 25.4;
}

std::vector<int> ThreadManager::getThreadTypeGroupMembers(const int threadType) const
{
    const auto& definition = checkedThreadDefinition(definitions, threadType);
    const ThreadTypeGroup* group = findThreadTypeGroup(definition.id, ThreadTypeSelector::Style);
    if (!group) {
        return {};
    }

    std::vector<int> members;
    for (const auto& id : group->ids) {
        const auto found = std::find_if(
            definitions.begin(),
            definitions.end(),
            [&id](const ThreadDefinition& candidate) { return candidate.id == id; }
        );
        if (found != definitions.end()) {
            members.push_back(static_cast<int>(found - definitions.begin()));
        }
    }
    return members;
}

std::vector<int> ThreadManager::getThreadSeriesGroupMembers(const int threadType) const
{
    checkedThreadDefinition(definitions, threadType);
    const int rTypeBase = findRelatedThreadType(threadType, ThreadRelationKind::RType, true);
    const int decimalBase = findRelatedThreadType(threadType, ThreadRelationKind::Decimal, true);
    const int baseType = rTypeBase >= 0 ? rTypeBase : decimalBase >= 0 ? decimalBase : threadType;
    const ThreadTypeGroup* group
        = findThreadTypeGroup(definitions[baseType].id, ThreadTypeSelector::PitchSeries);
    if (!group) {
        return {};
    }

    std::vector<int> members;
    for (const auto& id : group->ids) {
        const auto found = std::find_if(
            definitions.begin(),
            definitions.end(),
            [&id](const ThreadDefinition& candidate) { return candidate.id == id; }
        );
        if (found == definitions.end()) {
            continue;
        }
        int member = static_cast<int>(found - definitions.begin());
        if (rTypeBase >= 0) {
            member = findRelatedThreadType(member, ThreadRelationKind::RType, false);
            if (member < 0) {
                continue;
            }
        }
        else if (decimalBase >= 0) {
            member = findRelatedThreadType(member, ThreadRelationKind::Decimal, false);
            if (member < 0) {
                continue;
            }
        }
        members.push_back(member);
    }
    return members;
}

std::string ThreadManager::getThreadDesignations(
    const ResolvedThreadSelection& selection,
    const bool isLeftHanded,
    const std::string& threadClass,
    const bool truncated
)
{
    std::string designation = buildThreadDesignation(selection, isLeftHanded, threadClass);
    if (truncated && designation != "---" && selection.definition
        && supportsTruncation(*selection.definition)
        && designatesTruncation(selection.definition->id)) {
        designation += " trunc";
    }
    return designation;
}

std::string ThreadManager::buildThreadDesignation(
    const ResolvedThreadSelection& selection,
    const bool isLeftHanded,
    const std::string& threadClass
)
{
    if (!selection.definition) {
        return "---";
    }

    const ThreadDefinition& definition = *selection.definition;
    const bool isCustomSize = !selection.row.has_value();
    const bool hasRow = selection.row && *selection.row < definition.designations.size();
    const std::string designation = hasRow ? definition.designations[*selection.row]
                                           : std::string();
    const std::string& id = definition.id;
    const bool hasClass = !threadClass.empty() && threadClass != "None";
    const bool leftHanded = isLeftHanded && definition.allowsLeftHand;
    const std::string handSuffix = leftHanded ? " LH" : "";
    const bool isCustom = selection.customPitch;
    const std::string seriesCode = isCustom && !definition.customSeriesDesignation.empty()
        ? definition.customSeriesDesignation
        : id;

    const auto formatNumber = [](double value) {
        std::ostringstream oss;
        oss << std::noshowpoint << value;
        return oss.str();
    };
    const auto threadsPerInch = [&]() {
        const double tpi = 25.4 / selection.pitch;
        if (isCustom) {
            return formatTrimmedDecimal(tpi, 3);
        }
        for (const double step : {1.0, 0.5, 0.25, 0.125}) {
            const double candidate = std::round(tpi / step) * step;
            if (candidate <= 0.0 || std::abs(tpi - candidate) / candidate > 0.002) {
                continue;
            }
            const long wholeHalves = std::lround(candidate * 2.0);
            if (std::abs(candidate * 2.0 - static_cast<double>(wholeHalves)) > 1e-9) {
                return formatTrimmedDecimal(candidate, 3);
            }
            const std::string whole = std::to_string(wholeHalves / 2);
            return wholeHalves % 2 == 0 ? whole : whole + " 1/2";
        }
        return formatTrimmedDecimal(tpi, 3);
    };
    const auto inchSize = [&]() {
        if (!isCustomSize) {
            return designation;
        }
        if (definition.customSizeUnit == "in") {
            std::ostringstream oss;
            oss << std::fixed << std::setprecision(4) << selection.majorDiameter / 25.4;
            return oss.str();
        }
        return formatNumber(selection.majorDiameter);
    };

    if (id == "ISOMetricProfile" || id == "ISOMetricFineProfile") {
        std::string result = "M" + formatNumber(selection.majorDiameter);
        if (id == "ISOMetricFineProfile" || isCustom) {
            result += "x" + formatNumber(selection.pitch);
        }
        if (hasClass) {
            result += "-" + threadClass;
        }
        return result + handSuffix;
    }

    const std::string size = inchSize();
    if (size.empty()) {
        return "---";
    }

    if (isUnifiedThread(id)) {
        std::string result = size + "-" + threadsPerInch() + " " + seriesCode;
        if (hasClass) {
            result += "-" + threadClass;
        }
        return result + handSuffix;
    }

    if (id == "BSP") {
        return "G " + size + (hasClass ? " " + threadClass : std::string()) + handSuffix;
    }

    if (ThreadManager::isWhitworthThread(id)) {
        const bool selectedSeries = id == "WhitS" || id == "WhitSDecimal";
        const std::string whitworthCode = selectedSeries && !isCustom ? "Whit S" : seriesCode;
        bool hasDecimalVariant = false;
        if (isCustomSize && definition.decimalOf.empty()) {
            for (const auto& candidate : definitions) {
                if (&candidate != &definition && candidate.decimalOf == definition.id) {
                    hasDecimalVariant = true;
                    break;
                }
            }
        }
        const std::string whitworthSize = isCustomSize
            ? (hasDecimalVariant ? formatMixedFraction(selection.majorDiameter / 25.4)
                                 : formatTrimmedDecimal(selection.majorDiameter / 25.4, 4))
            : size;
        std::string result = whitworthSize + " in - " + threadsPerInch() + " " + whitworthCode
            + (leftHanded ? ", LH" : "");
        if (hasClass) {
            std::string lowerClass = threadClass;
            std::transform(
                lowerClass.begin(),
                lowerClass.end(),
                lowerClass.begin(),
                [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); }
            );
            result += " (" + lowerClass + ")";
        }
        return result;
    }

    if (isAnsiPipeThread(id)) {
        return size + "-" + threadsPerInch() + " " + id + (leftHanded ? "-LH" : "");
    }

    return size + handSuffix;
}

double ThreadManager::getThreadClassClearance(
    double pitch,
    const App::PropertyEnumeration& threadClass
) const
{
    const std::string className = threadClass.isValid() ? threadClass.getValueAsString() : "";
    if (className.size() < 2 || (className[1] != 'G' && className[1] != 'g')) {
        return 0.0;
    }
    for (const auto& data : ThreadClass_ISOmetric_data) {
        if (pitch <= data[0]) {
            return data[1];
        }
    }

    return 0.0;
}

int ThreadManager::findNearestThreadSize(const int threadType, const double diameter)
{
    const std::vector<double> threadDiameters = getThreadDiameterValues(threadType);

    if (threadDiameters.empty()) {
        return -1;
    }

    int bestIndex = 0;
    double bestDistance = std::abs(threadDiameters[0] - diameter);

    for (size_t i = 1; i < threadDiameters.size(); ++i) {

        const double currentDiameter = threadDiameters[i];

        const double distance = std::abs(currentDiameter - diameter);

        if (distance < bestDistance) {
            bestDistance = distance;
            bestIndex = static_cast<int>(i);
        }
    }

    return bestIndex;
}
std::optional<ThreadManager::ThreadSizeSelection> ThreadManager::findNearestMinorThreadSize(
    const int threadType,
    const double diameter,
    const std::string& series,
    const std::optional<double>& customPitch,
    const bool truncated
) const
{
    if (threadType < 0 || static_cast<size_t>(threadType) >= definitions.size()) {
        return std::nullopt;
    }

    const auto& definition = definitions[threadType];
    const std::vector<double> diameters = getThreadDiameterValues(threadType);
    std::optional<ThreadSizeSelection> bestSelection;
    double bestDistance = std::numeric_limits<double>::max();

    const size_t rowCount = std::min(definition.sizes.size(), definition.pitches.size());
    for (size_t row = 0; row < rowCount; ++row) {
        if (!customPitch && !rowMatchesSeries(definition, row, series)) {
            continue;
        }

        const double majorDiameter = parseThreadValue(definition.sizes[row]);
        const double rowPitch = parseThreadValue(definition.pitches[row]);

        int sizeIndex = -1;
        for (size_t i = 0; i < diameters.size(); ++i) {
            if (std::abs(diameters[i] - majorDiameter) < threadDefinitionTolerance) {
                sizeIndex = static_cast<int>(i);
                break;
            }
        }
        if (sizeIndex < 0) {
            continue;
        }

        if (customPitch) {
            double minorDiameter = 0.0;
            try {
                minorDiameter = std::abs(rowPitch - *customPitch) < threadDefinitionTolerance
                    ? getMinorDiameterForRow(definition, row, false)
                    : computeMinorDiameter(definition, majorDiameter, *customPitch, false);
            }
            catch (const Base::ValueError&) {
                continue;
            }
            if (truncated) {
                minorDiameter += truncationDiameterOffset(definition, *customPitch);
            }
            const double distance = std::abs(minorDiameter - diameter);
            if (distance < bestDistance) {
                bestDistance = distance;
                bestSelection = ThreadSizeSelection {sizeIndex, -1, minorDiameter};
            }
            continue;
        }

        const auto pitchRows = getThreadPitchRows(threadType, sizeIndex, series);
        int pitchIndex = -1;
        for (size_t i = 0; i < pitchRows.size(); ++i) {
            if (pitchRows[i].second == row) {
                pitchIndex = static_cast<int>(i);
                break;
            }
        }
        if (pitchIndex < 0) {
            continue;
        }

        const double minorDiameter = getMinorDiameterForRow(definition, row, false)
            + (truncated ? truncationDiameterOffset(definition, rowPitch) : 0.0);
        const double distance = std::abs(minorDiameter - diameter);
        if (distance < bestDistance) {
            bestDistance = distance;
            bestSelection = ThreadSizeSelection {sizeIndex, pitchIndex, minorDiameter};
        }
    }

    return bestSelection;
}

void ThreadManager::readThreadDefinitions()
{
    const std::vector<std::string> dirs {
        App::Application::getResourceDir() + "Mod/PartDesign/Resources/Thread",
        App::Application::getUserAppDataDir() + "PartDesign/Thread"
    };


    definitions.clear();

    for (const auto& dir : dirs) {
        const std::vector<Base::FileInfo> files {Base::FileInfo(dir).getDirectoryContent()};

        for (const auto& file : files) {
            if (file.extension() == "FCStd") {
                try {
                    auto definition = readThreadDefinition(file);

                    if (!definition) {
                        Base::Console().error(
                            "Failed to read thread definition: %s\n",
                            file.filePath().c_str()
                        );
                        continue;
                    }

                    definitions.push_back(std::move(*definition));
                }
                catch (const Base::Exception& e) {
                    Base::Console()
                        .error("Failed reading '%s': %s\n", file.filePath().c_str(), e.what());
                }
                catch (const std::exception& e) {
                    Base::Console()
                        .error("Failed reading '%s': %s\n", file.filePath().c_str(), e.what());
                }
            }
        }
    }

    // Match Hole's standard order and keep newly discovered standards at the end.
    const auto begin = std::begin(ThreadManager::ThreadTypeEnums);
    const auto end = std::end(ThreadManager::ThreadTypeEnums) - 1;
    std::stable_sort(
        definitions.begin(),
        definitions.end(),
        [begin, end](const ThreadDefinition& lhs, const ThreadDefinition& rhs) {
            return std::find(begin, end, lhs.id) < std::find(begin, end, rhs.id);
        }
    );
}

std::optional<ThreadDefinition> ThreadManager::readThreadDefinition(
    const Base::FileInfo& file
)
{
    auto* oldDoc = App::GetApplication().getActiveDocument();


    auto* doc = App::GetApplication().openDocument(file.filePath().c_str(), {false, true});

    if (!doc) {
        throw Base::RuntimeError("Unable to open thread definition.");
    }

    auto* currentDoc = App::GetApplication().getActiveDocument();


    try {
        auto definition = readThreadDocument(doc, file.filePath());

        App::GetApplication().closeDocument(doc->getName());

        if (oldDoc) {
            App::GetApplication().setActiveDocument(oldDoc->getName());
        }

        if (!definition) {
            return std::nullopt;
        }

        return definition;
    }
    catch (...) {
        App::GetApplication().closeDocument(doc->getName());

        if (oldDoc) {
            App::GetApplication().setActiveDocument(oldDoc->getName());
        }

        throw;
    }
}

std::optional<ThreadDefinition> ThreadManager::readThreadDocument(
    App::Document* doc,
    const std::string& source
) const
{
    if (!doc) {
        return std::nullopt;
    }

    auto metadata = ThreadManager::findMetadata(doc);

    if (!metadata) {
        return std::nullopt;
    }

    ThreadDefinition definition = *metadata;

    ThreadManager::findThreadProfiles(doc, definition, source);

    ThreadManager::findSpreadsheets(doc, definition);


    return definition;
}

namespace
{

double getSignedProfileArea(const TopoDS_Wire& wire)
{
    constexpr int samplesPerEdge = 32;
    std::vector<gp_Pnt> points;

    for (BRepTools_WireExplorer explorer(wire); explorer.More(); explorer.Next()) {
        TopoDS_Edge edge = TopoDS::Edge(explorer.Current());
        BRepAdaptor_Curve curve(edge);
        const double first = curve.FirstParameter();
        const double last = curve.LastParameter();
        const bool reversed = edge.Orientation() == TopAbs_REVERSED;

        for (int i = 0; i < samplesPerEdge; ++i) {
            const double ratio = static_cast<double>(i) / samplesPerEdge;
            const double parameter = reversed ? last - ratio * (last - first)
                                              : first + ratio * (last - first);
            points.push_back(curve.Value(parameter));
        }
    }

    if (points.size() < 3) {
        return 0.0;
    }

    double twiceArea = 0.0;
    for (size_t i = 0; i < points.size(); ++i) {
        const gp_Pnt& current = points[i];
        const gp_Pnt& next = points[(i + 1) % points.size()];
        twiceArea += current.X() * next.Y() - next.X() * current.Y();
    }
    return twiceArea / 2.0;
}

ThreadDefinition::Profile readThreadProfile(
    App::Document* doc,
    const char* objectName,
    bool truncatedCrest = false
)
{
    using Profile = ThreadDefinition::Profile;
    using ProfileStatus = ThreadDefinition::ProfileStatus;

    auto* object = doc->getObject(objectName);
    if (!object) {
        return {
            {},
            0.0,
            0.0,
            0.0,
            0.0,
            ProfileStatus::Missing,
            std::string("Object '") + objectName + "' was not found"
        };
    }

    auto* sketch = dynamic_cast<Part::Part2DObject*>(object);
    if (!sketch) {
        return {
            {},
            0.0,
            0.0,
            0.0,
            0.0,
            ProfileStatus::Invalid,
            std::string("Object '") + objectName + "' is not a 2D sketch object"
        };
    }

    if (sketch->isError()) {
        return {
            {},
            0.0,
            0.0,
            0.0,
            0.0,
            ProfileStatus::Invalid,
            std::string("Object '") + objectName + "' failed to recompute"
        };
    }

    if (!sketch->Placement.getValue().isIdentity(Precision::Confusion())) {
        return {
            {},
            0.0,
            0.0,
            0.0,
            0.0,
            ProfileStatus::Invalid,
            std::string("Object '") + objectName + "' must be placed on the XY plane"
        };
    }

    Part::TopoShape shape = sketch->Shape.getShape();
    if (shape.isNull()) {
        return {
            {},
            0.0,
            0.0,
            0.0,
            0.0,
            ProfileStatus::Invalid,
            std::string("Object '") + objectName + "' has no profile geometry"
        };
    }

    if (shape.shapeType() != TopAbs_WIRE) {
        return {
            {},
            0.0,
            0.0,
            0.0,
            0.0,
            ProfileStatus::Invalid,
            std::string("Object '") + objectName
                + "' must contain exactly one connected wire without loose geometry"
        };
    }

    if (!shape.isValid()) {
        return {
            {},
            0.0,
            0.0,
            0.0,
            0.0,
            ProfileStatus::Invalid,
            std::string("Object '") + objectName + "' contains invalid geometry"
        };
    }

    if (!shape.isClosed()) {
        return {
            {},
            0.0,
            0.0,
            0.0,
            0.0,
            ProfileStatus::Invalid,
            std::string("Object '") + objectName + "' must be a closed wire"
        };
    }

    const Base::BoundBox3d bounds = shape.getBoundBoxOptimal();
    const double tolerance = Precision::Confusion();
    if (bounds.MinZ < -tolerance || bounds.MaxZ > tolerance) {
        return {
            {},
            0.0,
            0.0,
            0.0,
            0.0,
            ProfileStatus::Invalid,
            std::string("Object '") + objectName + "' must be planar in XY"
        };
    }

    if (bounds.MinY < -tolerance || bounds.MaxY > 1.0 + tolerance) {
        return {
            {},
            0.0,
            0.0,
            0.0,
            0.0,
            ProfileStatus::Invalid,
            std::string("Object '") + objectName
                + "' must use normalized axial coordinates in the range 0..1"
        };
    }

    if (truncatedCrest) {
        if (bounds.MaxX > tolerance) {
            return {
                {},
                0.0,
                0.0,
                0.0,
                0.0,
                ProfileStatus::Invalid,
                std::string("Object '") + objectName
                    + "' must not reach beyond X = 0 at the major-radius reference"
            };
        }
    }
    else if (bounds.MinX > tolerance || bounds.MaxX < -tolerance) {
        return {
            {},
            0.0,
            0.0,
            0.0,
            0.0,
            ProfileStatus::Invalid,
            std::string("Object '") + objectName + "' must reach X = 0 at the major-radius reference"
        };
    }

    if (bounds.LengthX() <= tolerance || bounds.LengthY() <= tolerance) {
        return {
            {},
            0.0,
            0.0,
            0.0,
            0.0,
            ProfileStatus::Invalid,
            std::string("Object '") + objectName + "' has a degenerate profile"
        };
    }

    const TopoDS_Wire wire = TopoDS::Wire(shape.getShape());
    if (getSignedProfileArea(wire) <= tolerance * tolerance) {
        return {
            {},
            0.0,
            0.0,
            0.0,
            0.0,
            ProfileStatus::Invalid,
            std::string("Object '") + objectName
                + "' must be oriented counter-clockwise in the XY plane"
        };
    }

    BRepBuilderAPI_Copy copy(wire, Standard_True, Standard_False);
    if (!copy.IsDone() || copy.Shape().IsNull()) {
        return {
            {},
            0.0,
            0.0,
            0.0,
            0.0,
            ProfileStatus::Invalid,
            std::string("Object '") + objectName + "' could not be copied"
        };
    }

    return {
        Part::TopoShape(copy.Shape()),
        bounds.MinX,
        bounds.MaxX,
        bounds.MinY,
        bounds.MaxY,
        ProfileStatus::Valid,
        {}
    };
}

}  // namespace

void ThreadManager::findThreadProfiles(
    App::Document* doc,
    ThreadDefinition& definition,
    const std::string& source
)
{
    if (!doc) {
        definition.profile.status = ThreadDefinition::ProfileStatus::Invalid;
        definition.profile.diagnostic = "Document is null";
        Base::Console().warning(
            "Thread definition '%s': %s. Using the legacy profile.\n",
            source.c_str(),
            definition.profile.diagnostic.c_str()
        );
        return;
    }

    doc->recompute();

    definition.profile = readThreadProfile(doc, "ThreadProfile");
    if (definition.profile.status != ThreadDefinition::ProfileStatus::Valid) {
        Base::Console().warning(
            "Thread definition '%s': %s. Using the legacy profile.\n",
            source.c_str(),
            definition.profile.diagnostic.c_str()
        );
    }

    definition.externalProfile = readThreadProfile(doc, "ExternalThreadProfile");
    if (definition.externalProfile.status == ThreadDefinition::ProfileStatus::Invalid) {
        Base::Console().warning(
            "Thread definition '%s': %s. The common profile will be used for external threads.\n",
            source.c_str(),
            definition.externalProfile.diagnostic.c_str()
        );
    }

    definition.truncatedProfile = readThreadProfile(doc, "TruncatedThreadProfile", true);
    if (definition.truncatedProfile.status != ThreadDefinition::ProfileStatus::Valid
        && definition.truncatedDefault) {
        Base::Console().warning(
            "Thread definition '%s': %s. Truncated threads will not be offered.\n",
            source.c_str(),
            definition.truncatedProfile.diagnostic.c_str()
        );
    }
}


std::optional<ThreadDefinition> ThreadManager::findMetadata(App::Document* doc)
{

    ThreadDefinition definition;

    if (!doc) {
        Base::Console().error("Document is null.\n");
        return std::nullopt;
    }

    auto* obj = doc->getObject("VarSet");
    if (!obj) {
        Base::Console().error("Object 'VarSet' was not found.\n");
        return std::nullopt;
    }

    auto* varset = dynamic_cast<App::VarSet*>(obj);
    if (!varset) {
        Base::Console().error("Object 'VarSet' has invalid type.\n");
        return std::nullopt;
    }

    auto* propId = varset->getPropertyByName("id");
    if (!propId) {
        Base::Console().error("Property 'id' was not found in VarSet.\n");
        return std::nullopt;
    }

    auto* idProp = dynamic_cast<App::PropertyString*>(propId);
    if (!idProp) {
        Base::Console().error("Property 'id' is not string.\n");
        return std::nullopt;
    }

    definition.id = idProp->getValue();

    if (definition.id.empty()) {
        Base::Console().error("Thread resource property 'id' is empty.\n");
        return std::nullopt;
    }

    auto* propName = varset->getPropertyByName("name");
    if (!propName) {
        Base::Console().error("Property 'name' was not found in VarSet.\n");
        return std::nullopt;
    }

    auto* nameProp = dynamic_cast<App::PropertyString*>(propName);
    if (!nameProp) {
        Base::Console().error("Property 'name' is not string.\n");
        return std::nullopt;
    }

    definition.name = nameProp->getValue();

    if (definition.name.empty()) {
        Base::Console().error("Thread resource property 'name' is empty.\n");
        return std::nullopt;
    }

    if (auto* prop = varset->getPropertyByName("PitchSelectable")) {
        if (auto* boolProp = dynamic_cast<App::PropertyBool*>(prop)) {
            definition.pitchSelectable = boolProp->getValue();
        }
        else {
            Base::Console().log(
                "Property 'PitchSelectable' found in VarSet but is not bool. Defaulting to true.\n"
            );
        }
    }

    if (auto* prop = varset->getPropertyByName("LeftHand")) {
        if (auto* boolProp = dynamic_cast<App::PropertyBool*>(prop)) {
            definition.allowsLeftHand = boolProp->getValue();
        }
        else {
            Base::Console().log(
                "Property 'LeftHand' found in VarSet but is not bool. Defaulting to true.\n"
            );
        }
    }

    auto* propIsConical = varset->getPropertyByName("Conical");
    if (propIsConical) {
        auto* isConicalProp = dynamic_cast<App::PropertyBool*>(propIsConical);
        if (isConicalProp) {
            definition.isConical = isConicalProp->getValue();
        }
        else {
            Base::Console().log(
                "Property 'isConical' found in VarSet but is not bool. Defaulting to false.\n"
            );
            definition.isConical = false;
        }
    }
    else {
        definition.isConical = false;
    }

    auto* propInternalOnly = varset->getPropertyByName("InternalOnly");
    if (propInternalOnly) {
        auto* internalOnlyProp = dynamic_cast<App::PropertyBool*>(propInternalOnly);
        if (internalOnlyProp) {
            definition.isInternalOnly = internalOnlyProp->getValue();
        }
        else {
            Base::Console().log(
                "Property 'InternalOnly' found in VarSet but is not bool. Defaulting to false.\n"
            );
        }
    }

    if (auto* prop = varset->getPropertyByName("ExternalOnly")) {
        if (auto* boolProp = dynamic_cast<App::PropertyBool*>(prop)) {
            definition.isExternalOnly = boolProp->getValue();
        }
        else {
            Base::Console().log(
                "Property 'ExternalOnly' found in VarSet but is not bool. Defaulting to false.\n"
            );
        }
    }

    if (auto* prop = varset->getPropertyByName("RTypeOf")) {
        if (auto* stringProp = dynamic_cast<App::PropertyString*>(prop)) {
            definition.rTypeOf = stringProp->getValue();
        }
        else {
            Base::Console().log("Property 'RTypeOf' found in VarSet but is not string. Ignoring it.\n");
        }
    }

    const auto readString = [varset](const char* name, std::string& target) {
        auto* prop = varset->getPropertyByName(name);
        if (!prop) {
            return;
        }
        if (auto* stringProp = dynamic_cast<App::PropertyString*>(prop)) {
            target = stringProp->getValue();
        }
        else {
            Base::Console().log(
                "Property '%s' found in VarSet but is not string. Ignoring it.\n",
                name
            );
        }
    };
    const auto readBool = [varset](const char* name, bool& target) {
        auto* prop = varset->getPropertyByName(name);
        if (!prop) {
            return;
        }
        if (auto* boolProp = dynamic_cast<App::PropertyBool*>(prop)) {
            target = boolProp->getValue();
        }
        else {
            Base::Console().log(
                "Property '%s' found in VarSet but is not bool. Ignoring it.\n",
                name
            );
        }
    };
    const auto readUnit = [&readString, &definition](
                              const char* name,
                              std::string& target,
                              const std::vector<std::string>& allowed
                          ) {
        std::string unit = target;
        readString(name, unit);
        if (std::find(allowed.begin(), allowed.end(), unit) == allowed.end()) {
            Base::Console().warning(
                "Thread definition '%s': property '%s' has unsupported value '%s'. Using '%s'.\n",
                definition.id.c_str(),
                name,
                unit.c_str(),
                target.c_str()
            );
            return;
        }
        target = unit;
    };

    readString("Standard", definition.standard);
    readBool("CustomPitch", definition.customPitch);
    readUnit("PitchUnit", definition.pitchUnit, {"mm", "tpi"});
    readBool("CustomSize", definition.customSize);
    readUnit("CustomSizeUnit", definition.customSizeUnit, {"mm", "in"});
    readString("CustomSeriesDesignation", definition.customSeriesDesignation);
    readString("DecimalOf", definition.decimalOf);
    readBool("SeriesFirst", definition.seriesFirst);

    if (auto* prop = varset->getPropertyByName("Truncated")) {
        if (auto* boolProp = dynamic_cast<App::PropertyBool*>(prop)) {
            definition.truncatedDefault = boolProp->getValue();
        }
        else {
            Base::Console().log("Property 'Truncated' found in VarSet but is not bool. Ignoring it.\n");
        }
    }

    if (definition.customSize && !definition.customPitch) {
        Base::Console().warning(
            "Thread definition '%s': 'CustomSize' requires 'CustomPitch'. Ignoring 'CustomSize'.\n",
            definition.id.c_str()
        );
        definition.customSize = false;
    }

    return definition;
}


void ThreadManager::findSpreadsheets(App::Document* doc, ThreadDefinition& definition)
{
    std::vector<std::string> sizes;
    std::vector<std::string> minorDiameters;
    std::vector<std::string> pitches;
    std::vector<std::string> designations;
    std::vector<std::string> tapDrills;
    std::vector<std::string> internalClearances;
    std::vector<std::string> externalClearances;
    std::vector<std::string> series;

    const std::map<std::string, std::vector<std::string>*> columnTargets = {
        {"designation", &designations},
        {"size", &sizes},
        {"minordiameter", &minorDiameters},
        {"pitch", &pitches},
        {"tapdrill", &tapDrills},
        {"internalclearance", &internalClearances},
        {"externalclearance", &externalClearances},
        {"series", &series}
    };

    auto sanitizeString = [](std::string str, bool lower) -> std::string {
        str.erase(std::remove(str.begin(), str.end(), '\''), str.end());
        str.erase(std::remove(str.begin(), str.end(), '\"'), str.end());
        if (lower) {
            std::transform(str.begin(), str.end(), str.begin(), [](unsigned char ch) {
                return static_cast<char>(std::tolower(ch));
            });
        }
        return str;
    };

    for (auto* docObj : doc->getObjects()) {
        if (docObj && docObj->getTypeId().isDerivedFrom(Spreadsheet::Sheet::getClassTypeId())) {
            auto* sheet = static_cast<Spreadsheet::Sheet*>(docObj);
            auto [start, end] = sheet->getUsedRange();
            if (!start.isValid() || !end.isValid()) {
                continue;
            }

            std::map<std::string, int> headerToCol;

            for (int col = start.col(); col <= end.col(); ++col) {
                if (auto* cell = sheet->getCell(App::CellAddress(0, col))) {
                    std::string headerName;
                    if (cell->getStringContent(headerName) && !headerName.empty()) {
                        std::string cleanHeader = sanitizeString(headerName, true);
                        headerToCol[cleanHeader] = col;
                    }
                }
            }

            std::map<std::string, int> resolvedColumns;
            for (const auto& [name, target] : columnTargets) {
                auto it = headerToCol.find(name);
                if (it != headerToCol.end()) {
                    resolvedColumns[name] = it->second;
                }
            }

            for (int row = 1; row <= end.row(); ++row) {
                // Collect a complete record before appending any row-associated fields.
                std::map<std::string, std::string> values;
                for (const auto& [name, target] : columnTargets) {
                    std::string value;
                    auto colIt = resolvedColumns.find(name);
                    if (colIt != resolvedColumns.end()) {
                        if (auto* cell = sheet->getCell(App::CellAddress(row, colIt->second))) {
                            cell->getStringContent(value);
                        }
                    }
                    values[name] = sanitizeString(value, false);
                }

                // Clearance columns contain independent enumeration options, not row data.
                for (const auto& name : {"internalclearance", "externalclearance"}) {
                    if (!values[name].empty()) {
                        columnTargets.at(name)->push_back(values[name]);
                    }
                }

                const bool hasRowData = std::any_of(values.begin(), values.end(), [](const auto& item) {
                    return item.first != "internalclearance" && item.first != "externalclearance"
                        && !item.second.empty();
                });
                if (!hasRowData) {
                    continue;
                }
                if (values["size"].empty() || values["pitch"].empty()) {
                    Base::Console().warning(
                        "Thread definition '%s', spreadsheet '%s', row %d: "
                        "missing size or pitch; skipping row.\n",
                        definition.id.c_str(),
                        sheet->getNameInDocument(),
                        row + 1
                    );
                    continue;
                }
                try {
                    if (parseThreadValue(values["size"]) <= 0.0
                        || parseThreadValue(values["pitch"]) <= 0.0) {
                        throw Base::ValueError("Size and pitch must be greater than zero");
                    }
                }
                catch (const Base::Exception& e) {
                    Base::Console().warning(
                        "Thread definition '%s', spreadsheet '%s', row %d: %s; skipping row.\n",
                        definition.id.c_str(),
                        sheet->getNameInDocument(),
                        row + 1,
                        e.what()
                    );
                    continue;
                }
                for (const auto& [name, target] : columnTargets) {
                    if (name != "internalclearance" && name != "externalclearance") {
                        target->push_back(values[name]);
                    }
                }
            }
        }
    }

    if (definition.pitchUnit == "tpi") {
        for (auto& pitch : pitches) {
            if (pitch.empty()) {
                continue;
            }
            std::ostringstream oss;
            oss << std::setprecision(17) << 25.4 / parseThreadValue(pitch);
            pitch = oss.str();
        }
    }

    if (sizes.size() != pitches.size()) {
        throw Base::RuntimeError("Thread definition size and pitch tables do not match");
    }

    definition.designations = std::move(designations);
    definition.sizes = std::move(sizes);
    definition.minorDiameters = std::move(minorDiameters);
    definition.pitches = std::move(pitches);
    definition.tapDrills = std::move(tapDrills);
    definition.internalClearances = std::move(internalClearances);
    definition.externalClearances = std::move(externalClearances);

    definition.seriesNames.clear();
    const bool hasSeries = std::any_of(series.begin(), series.end(), [](const std::string& name) {
        return !name.empty();
    });
    if (hasSeries) {
        for (size_t row = 0; row < series.size(); ++row) {
            const std::string& name = series[row];
            if (name.empty()) {
                Base::Console().warning(
                    "Thread definition '%s': a row with size '%s' has no series and cannot be "
                    "selected.\n",
                    definition.id.c_str(),
                    row < sizes.size() ? sizes[row].c_str() : ""
                );
                continue;
            }
            if (std::find(definition.seriesNames.begin(), definition.seriesNames.end(), name)
                == definition.seriesNames.end()) {
                definition.seriesNames.push_back(name);
            }
        }
    }
    definition.series = std::move(series);
}

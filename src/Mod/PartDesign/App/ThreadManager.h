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

#pragma once

#include <BRepAdaptor_Curve.hxx>
#include <TopoDS_Wire.hxx>

#include <Mod/Part/App/TopoShape.h>
#include <Mod/PartDesign/PartDesignGlobal.h>

namespace App
{
class VarSet;
}

namespace PartDesign
{

static constexpr size_t ThreadClass_ISOmetric_data_size_utils = 25;

    struct CustomThreadValues
    {
        std::optional<double> pitch;
        std::optional<double> size;
    };

    class ThreadDefinition
    {
    public:
        enum class ProfileStatus
        {
            Missing,
            Valid,
            Invalid
        };

        struct Profile
        {
            Part::TopoShape wire;
            double minX {0.0};
            double maxX {0.0};
            double minY {0.0};
            double maxY {0.0};
            ProfileStatus status {ProfileStatus::Missing};
            std::string diagnostic;
        };

        std::string id;
        std::string name;
        bool isConical {false};
        bool isInternalOnly {false};
        bool isExternalOnly {false};
        bool pitchSelectable {true};
        bool allowsLeftHand {true};
        std::string rTypeOf;
        std::string decimalOf;
        bool seriesFirst {false};
        std::vector<std::string> sizes;
        std::vector<std::string> minorDiameters;
        std::vector<std::string> pitches;
        std::vector<std::string> designations;
        std::vector<std::string> tapDrills;
        std::vector<std::string> internalClearances;
        std::vector<std::string> externalClearances;
        std::vector<std::string> series;
        std::vector<std::string> seriesNames;
        std::string standard;
        bool customPitch {false};
        std::string pitchUnit {"mm"};
        bool customSize {false};
        std::string customSizeUnit {"mm"};
        std::string customSeriesDesignation;
        Profile profile;
        Profile externalProfile;
        bool hasTruncatedDefault {false};
        bool truncatedDefault {false};
        Profile truncatedProfile;

        bool supportsTruncation() const;
        double truncationDiameterOffset(double pitch) const;
        bool rowMatchesSeries(size_t row, const std::string& seriesName) const;
    };

class PartDesignExport ThreadManager
{
public:
    ThreadManager();

    enum class RelationType
    {
        RType,
        Decimal
    };

    static constexpr double threadDefinitionTolerance = 0.001;
    static bool isWhitworthThread(const std::string& threadType);
    static const ThreadDefinition::Profile* selectThreadProfile(
        const ThreadDefinition& definition,
        bool isInternalThread,
        bool truncated
    );
    static int threadTypeFromId(const std::string& id);

    std::vector<double> getThreadDiameterValues(const int threadType) const;
    std::vector<std::string> getThreadDiameterLabels(const int threadType) const;
    std::vector<std::string> getThreadMinorDiameters(const int threadType);
    double getMinorDiameter(
        const int threadType,
        const int size,
        const int pitch,
        const std::string& series = {},
        const CustomThreadValues& custom = {}
    ) const;
    struct ResolvedThreadSelection
    {
        const ThreadDefinition* definition {nullptr};
        std::optional<size_t> row;
        double majorDiameter {0.0};
        double pitch {0.0};
        bool customPitch {false};
        int sizeIndex {-1};
        int pitchIndex {-1};
        double minorDiameter {0.0};
    };

    double getSupportDiameter(
        const ResolvedThreadSelection& selection,
        const bool isInternalThread,
        const bool truncated = false
    ) const;
    double getMajorDiameterForMinor(
        const int threadType,
        const double minorDiameter,
        const double pitch,
        const bool truncated = false
    ) const;
    std::vector<std::string> getThreadPitches(
        const int threadType,
        const int threadDiameter,
        const std::string& series = {}
    ) const;
    double getThreadPitch(
        const int threadType,
        const int threadDiameter,
        const int threadPitch,
        const std::string& series = {},
        const CustomThreadValues& custom = {}
    ) const;
    std::vector<std::string> getThreadSeriesForSize(
        const int threadType,
        const int threadDiameter
    ) const;
    std::vector<std::string> getThreadClasses(const int threadType, const bool isInternal) const;
    const ThreadDefinition& getThreadDefinition(const App::PropertyEnumeration& threadType) const;
    const ThreadDefinition* findThreadDefinition(int threadType) const;
    const ThreadDefinition* findSeries(int threadType) const;
    std::string getThreadStandardName(const int threadType) const;
    int findRelatedType(int threadType, RelationType kind, bool findBase) const;
    double roundCustomThreadSize(const int threadType, const double size) const;
    std::vector<int> getThreadTypeGroupMembers(const int threadType) const;
    std::vector<int> getThreadSeriesGroupMembers(const int threadType) const;
    std::string getThreadDesignations(
        const ResolvedThreadSelection& selection,
        const bool isLeftHanded,
        const std::string& threadClass,
        const bool truncated = false
    );

    static const char* ThreadTypeEnums[];
    static const char* ThreadTypeNameEnums[];
    static const double ThreadClass_ISOmetric_data[ThreadClass_ISOmetric_data_size_utils][2];

    void readThreadDefinitions();

    static std::optional<ThreadDefinition> findMetadata(App::Document* doc);
    static void findSpreadsheets(App::Document* doc, ThreadDefinition& definition);
    static void findThreadProfiles(
        App::Document* doc,
        ThreadDefinition& definition,
        const std::string& source = "<document>"
    );

    std::vector<std::string> getThreadTypeEnums() const;
    std::vector<std::string> getThreadTypeNameEnums() const;

    int findNearestThreadSize(const int threadType, const double size);
    ResolvedThreadSelection findNearestMinorThreadSize(
        const int threadType,
        const double diameter,
        const std::string& series = {},
        const std::optional<double>& customPitch = std::nullopt,
        const bool truncated = false
    ) const;

    ResolvedThreadSelection resolveThreadSelection(
        int threadType,
        int sizeIndex,
        int pitchIndex,
        const std::string& series = {},
        const CustomThreadValues& custom = {}
    ) const;
    double getThreadClassClearance(double pitch, const App::PropertyEnumeration& threadClass) const;
    static std::string formatTrimmedDecimal(double value, int maxDecimals);
private:
    static std::vector<double> getThreadDiameterValues(const ThreadDefinition& definition);
    std::vector<std::pair<double, size_t>> getThreadPitchRows(
        const int threadType,
        const int threadDiameter,
        const std::string& series
    ) const;
    std::optional<double> estimateKnownMinorDiameter(
        const std::string& threadDefinitionId,
        double majorDiameter,
        double pitch
    ) const;
    double getMinorDiameterForRow(
        const ThreadDefinition& definition,
        size_t row,
        bool preferExternalProfile
    ) const;
    double getMinorDiameterForRow(
        const ThreadDefinition& definition,
        size_t row,
        double majorDiameter,
        double pitch,
        bool preferExternalProfile
    ) const;
    int findDefinitionIndex(const std::string& id) const;
    double computeMinorDiameter(
        const ThreadDefinition& definition,
        double majorDiameter,
        double pitch,
        bool preferExternalProfile
    ) const;
    double getMinorDiameterForSelection(
        const ResolvedThreadSelection& selection,
        bool preferExternalProfile
    ) const;
    std::string buildThreadDesignation(
        const ResolvedThreadSelection& selection,
        const bool isLeftHanded,
        const std::string& threadClass
    );
    const ThreadDefinition& checkedThreadDefinition(int threadType) const;
    static const std::vector<std::string>& ansiPipeThreadIds();
    static bool isAnsiPipeThread(const std::string& threadType);
    static bool isUnifiedThread(const std::string& threadType, bool includeRType = true);
    static bool usesNominalSizeLabels(const std::string& threadType);
    static const std::vector<std::string>* findThreadGroupIds(
        const std::string& id,
        bool pitchSeries
    );
    static bool designatesTruncation(const std::string& threadType);
    static std::string toLower(std::string text);
    static std::string formatNumber(double value);
    static bool isPositiveFinite(const std::optional<double>& value);
    static std::string formatThreadsPerInch(double pitch, bool isCustom);
    static std::string formatMixedFraction(double inches);
    static double fractionalSizeStep(double inches);
    static double parseThreadValue(const std::string& value);
    static void readVarSetString(App::VarSet* varset, const char* name, std::string& target);
    static void readVarSetBool(App::VarSet* varset, const char* name, bool& target);
    static void readVarSetUnit(
        App::VarSet* varset,
        const std::string& definitionId,
        const char* name,
        std::string& target,
        const std::vector<std::string>& allowed
    );
    static std::string sanitizeSpreadsheetText(std::string text, bool lower);
    static double getSignedProfileArea(const TopoDS_Wire& wire);
    static ThreadDefinition::Profile readThreadProfile(
        App::Document* doc,
        const char* objectName,
        bool truncatedCrest = false
    );

    static constexpr double minorDiameterFuseOverlap = 0.01;

    // TODO: ThreadLibrary should be static member or singleton to improve performance
    ThreadDefinition emptyDefinition;
    std::vector<ThreadDefinition> definitions;
    std::optional<ThreadDefinition> readThreadDefinition(const Base::FileInfo& file);
    std::optional<ThreadDefinition> readThreadDocument(
        App::Document* doc,
        const std::string& source
    ) const;
};

}  // namespace PartDesign

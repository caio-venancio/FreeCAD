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
#include <cmath>
#include <iomanip>
#include <sstream>
#include <stdexcept>

#include <BRepAlgoAPI_Common.hxx>
#include <BRepPrimAPI_MakeCylinder.hxx>
#include <gp_Lin.hxx>
#include <Bnd_Box.hxx>
#include <BRepBndLib.hxx>
#include <TopExp_Explorer.hxx>
#include <TopTools_ListOfShape.hxx>

#include <Base/Tools.h>
#include <Mod/Part/App/TopoShapeOpCode.h>

#include "FeatureThread.h"
#include "FeatureDressUp.h"
#include "ThreadUtils.h"

namespace PartDesign
{

PROPERTY_SOURCE(PartDesign::Thread, PartDesign::DressUp)

Thread::Thread()
{
    addSubType = FeatureAddSub::Additive;

    threadManager.readThreadDefinitions();

    ADD_PROPERTY_TYPE(
        ThreadType,
        (0L),
        "Thread",
        App::Prop_None,
        QT_TRANSLATE_NOOP("App::Property", "Thread type")
    );
    ThreadType.setEnums(threadManager.getThreadTypeEnums());

    ADD_PROPERTY_TYPE(
        ThreadTypeName,
        (0L),
        "Thread",
        App::Prop_None,
        QT_TRANSLATE_NOOP("App::Property", "Thread type name")
    );
    ThreadTypeName.setEnums(threadManager.getThreadTypeNameEnums());

    ADD_PROPERTY_TYPE(
        ThreadDiameter,
        (0.0),
        "Thread",
        App::Prop_None,
        QT_TRANSLATE_NOOP("App::Property", "Thread major diameter")
    );

    ADD_PROPERTY_TYPE(
        ThreadSize,
        (0L),
        "Thread",
        App::Prop_None,
        QT_TRANSLATE_NOOP("App::Property", "Thread size")
    );
    ThreadSize.setEnums(threadManager.getThreadDiameterLabels(ThreadType.getValue()));

    ADD_PROPERTY_TYPE(
        ThreadSeries,
        (0L),
        "Thread",
        App::Prop_None,
        QT_TRANSLATE_NOOP("App::Property", "Pitch series")
    );
    const auto* initialDef = threadManager.findThreadDefinition(ThreadType.getValue());
    ThreadSeries.setEnums(initialDef ? initialDef->seriesNames : std::vector<std::string> {});

    ADD_PROPERTY_TYPE(
        ThreadSizePitch,
        (0L),
        "Thread",
        App::Prop_None,
        QT_TRANSLATE_NOOP("App::Property", "Thread size")
    );
    ThreadSizePitch.setEnums(threadManager.getThreadPitches(
        ThreadType.getValue(),
        ThreadSize.getValue(),
        getThreadSeriesName()
    ));

    ADD_PROPERTY_TYPE(
        ThreadDirection,
        (0L),
        "Thread",
        App::Prop_None,
        QT_TRANSLATE_NOOP("App::Property", "Thread direction")
    );
    ThreadDirection.setEnums(ThreadUtils::ThreadDirectionEnums);

    ADD_PROPERTY_TYPE(
        DepthType,
        (0L),
        "Thread",
        App::Prop_None,
        QT_TRANSLATE_NOOP("App::Property", "Type")
    );
    DepthType.setEnums(ThreadUtils::DepthTypeEnums);

    ADD_PROPERTY_TYPE(
        Depth,
        (25.0),
        "Thread",
        App::Prop_None,
        QT_TRANSLATE_NOOP("App::Property", "Length")
    );

    ADD_PROPERTY_TYPE(
        ThreadClass,
        (0L),
        "Thread",
        App::Prop_None,
        QT_TRANSLATE_NOOP("App::Property", "Thread class")
    );
    ThreadClass.setEnums(ThreadUtils::ThreadClass_None_Enums);

    ADD_PROPERTY_TYPE(
        UseCustomThreadClearance,
        (false),
        "Thread",
        App::Prop_None,
        QT_TRANSLATE_NOOP("App::Property", "Use custom thread clearance")
    );

    ADD_PROPERTY_TYPE(
        CustomThreadClearance,
        (0.0),
        "Thread",
        App::Prop_None,
        QT_TRANSLATE_NOOP("App::Property", "Custom thread clearance (overrides ThreadClass)")
    );

    ADD_PROPERTY_TYPE(
        UseCustomThreadPitch,
        (false),
        "Thread",
        App::Prop_None,
        QT_TRANSLATE_NOOP("App::Property", "Use custom thread pitch")
    );

    ADD_PROPERTY_TYPE(
        CustomThreadPitch,
        (0.0),
        "Thread",
        App::Prop_None,
        QT_TRANSLATE_NOOP("App::Property", "Custom thread pitch (overrides ThreadSizePitch)")
    );

    ADD_PROPERTY_TYPE(
        UseCustomThreadSize,
        (false),
        "Thread",
        App::Prop_None,
        QT_TRANSLATE_NOOP("App::Property", "Use custom thread size (also uses the custom pitch)")
    );

    ADD_PROPERTY_TYPE(
        CustomThreadSize,
        (0.0),
        "Thread",
        App::Prop_None,
        QT_TRANSLATE_NOOP("App::Property", "Custom thread major diameter (overrides ThreadSize)")
    );

    ADD_PROPERTY_TYPE(
        ThreadTruncated,
        (false),
        "Thread",
        App::Prop_None,
        QT_TRANSLATE_NOOP(
            "App::Property",
            "Flat crests: at the major diameter of external threads and at the minor diameter of "
            "internal threads"
        )
    );

    ADD_PROPERTY_TYPE(
        ThreadDesignation,
        ("---"),
        "Thread",
        App::Prop_None,
        QT_TRANSLATE_NOOP("App::Property", "Name")
    );

    ADD_PROPERTY_TYPE(
        LateralFace,
        (nullptr),
        "Thread",
        (App::PropertyType)(App::Prop_None),
        QT_TRANSLATE_NOOP("App::Property", "LateralFace")
    );

    ADD_PROPERTY_TYPE(
        StartPlane,
        (nullptr),
        "Thread",
        App::Prop_None,
        QT_TRANSLATE_NOOP("App::Property", "Reference geometry where thread will start")
    );

    ADD_PROPERTY_TYPE(
        UpToGeometry,
        (nullptr),
        "Thread",
        App::Prop_None,
        QT_TRANSLATE_NOOP("App::Property", "Reference geometry where thread will end")
    );

    ADD_PROPERTY_TYPE(
        ModelThread,
        (false),
        "Thread",
        App::Prop_None,
        QT_TRANSLATE_NOOP("App::Property", "Model actual thread")
    );

    ADD_PROPERTY_TYPE(
        CosmeticThread,
        (true),
        "Thread",
        App::Prop_None,
        QT_TRANSLATE_NOOP("App::Property", "Texture the thread")
    );

    ADD_PROPERTY_TYPE(
        Diameter,
        (0.0),
        "Thread",
        App::Prop_None,
        QT_TRANSLATE_NOOP("App::Property", "Diameter")
    );

    ADD_PROPERTY_TYPE(
        IsInternal,
        (false),
        "Thread",
        App::Prop_None,
        QT_TRANSLATE_NOOP("App::Property", "Thread is internal")
    );

    try {
        updateThreadClasses();
        updateProperties();
        ThreadTruncated.setValue(threadManager.getThreadDefinition(ThreadType).truncatedDefault);
    }
    catch (const Base::Exception& e) {
        Base::Console().warning("Thread: %s\n", e.what());
    }
}

Thread::ThreadExtent Thread::resolveThreadExtent()
{
    Part::TopoShape base = getBaseTopoShape();
    base.setTransform(Base::Matrix4D());
    double faceHeight = 0.0;
    double startOffset = 0.0;
    return resolveThreadExtent(base, faceHeight, startOffset);
}

Thread::ThreadExtent Thread::resolveThreadExtent(
    const Part::TopoShape& base,
    double& faceHeight,
    double& startOffset
)
{
    const gp_Dir direction(threadUtils.getThreadZAxis(LateralFace));
    const gp_Pnt origin = threadUtils.getThreadStartPoint(LateralFace, StartPlane);
    const gp_Pnt faceStart = threadUtils.getPointFromFace(LateralFace, direction, false);
    const gp_Pnt faceEnd = threadUtils.getPointFromFace(LateralFace, direction, true);
    const double cylinderHeight = faceStart.Distance(faceEnd);
    const double projStart = gp_Vec(faceStart, origin).Dot(gp_Vec(direction));

    faceHeight = cylinderHeight;
    startOffset = projStart;

    const std::string method(DepthType.getValueAsString());
    double length = 0.0;

    if (method == "Dimension") {
        const double availableLength = cylinderHeight - projStart;
        length = std::min(Depth.getValue(), availableLength);
    }
    else if (method == "UpToFirst") {
        const ThreadManager::ResolvedThreadSelection selection
            = threadManager.resolveThreadSelection(
                ThreadType.getValue(),
                ThreadSize.getValue(),
                ThreadSizePitch.getValue(),
                getThreadSeriesName(),
                getCustomThreadValues()
            );
        const double clearance = computeClearance(selection.pitch);
        const double majorRadius = selection.majorDiameter / 2.0
            + (IsInternal.getValue() ? clearance : -clearance);
        length = threadUtils.getUpToFirstLength(
            LateralFace,
            StartPlane,
            base,
            majorRadius
        );
    }
    else if (method == "ThroughAll") {
        length = threadUtils.isConicalFace(LateralFace)
            ? gp_Vec(origin, faceEnd).Dot(gp_Vec(direction))
            : cylinderHeight;
    }
    else if (method == "UpToGeometry") {
        // TODO: limit UpToGeometry to not be upper than startplane
        length = threadUtils.getUpToGeometryLength(UpToGeometry, LateralFace, StartPlane);
    }
    else {
        throw Base::ValueError(
            QT_TRANSLATE_NOOP("Exception", "Thread error: Unsupported length specification")
        );
    }

    if (!std::isfinite(length) || length <= Precision::Confusion()) {
        throw Base::ValueError(QT_TRANSLATE_NOOP("Exception", "Thread error: Invalid Thread depth"));
    }

    return {origin, direction, length};
}

App::DocumentObjectExecReturn* Thread::execute()
try {
    AddSubShape.setValue(Part::TopoShape());
    reducedBasePreviewShape = Part::TopoShape();

    Part::TopoShape base;
    try {
        base = getBaseTopoShape();
    }
    catch (const Base::Exception& e) {
        return new App::DocumentObjectExecReturn(e.what());
    }
    base.setTransform(Base::Matrix4D());

    const bool isThreadEmpty = (LateralFace.getValue() == nullptr);

    if ((!ModelThread.getValue() && !CosmeticThread.getValue()) || isThreadEmpty) {
        this->positionByBaseFeature();
        this->Shape.setValue(base);
        return App::DocumentObject::StdReturn;
    }

    auto* const res = threadUtils.validateParameters(LateralFace);
    if (res != App::DocumentObject::StdReturn) {
        Base::Console().error("Failed to create thread:\n%s\n", res->Why.c_str());
        return res;
    }

    IsInternal.setValue(threadUtils.isInternalFace(LateralFace, base.getShape()));
    addSubType = IsInternal.getValue() ? FeatureAddSub::Subtractive : FeatureAddSub::Additive;

    double diameter;
    try {
        diameter = threadUtils.getLateralFaceDiameter(LateralFace, StartPlane);
    }
    catch (const Base::Exception& e) {
        return new App::DocumentObjectExecReturn(e.what());
    }
    catch (const Standard_Failure& e) {
        return new App::DocumentObjectExecReturn(e.GetMessageString());
    }
    Diameter.setValue(diameter);

    const std::string series = getThreadSeriesName();
    const CustomThreadValues custom = getCustomThreadValues();
    const bool truncated = isThreadTruncated();

    bool sizeMismatch = false;
    bool pitchMismatch = false;
    double definedDiameter = 0.0;
    if (custom.size) {
        const ThreadManager::ResolvedThreadSelection selection
            = threadManager.resolveThreadSelection(
                ThreadType.getValue(),
                ThreadSize.getValue(),
                ThreadSizePitch.getValue(),
                series,
                custom
            );
        definedDiameter = threadManager.getSupportDiameter(
            selection,
            IsInternal.getValue(),
            truncated
        );
    }
    else if (!IsInternal.getValue()) {
        const std::vector<double> diameters = threadManager.getThreadDiameterValues(
            ThreadType.getValue()
        );
        const int nearestSize = threadManager.findNearestThreadSize(
            ThreadType.getValue(),
            diameter
        );
        if (nearestSize < 0 || nearestSize >= static_cast<int>(diameters.size())) {
            return new App::DocumentObjectExecReturn(
                QT_TRANSLATE_NOOP("Exception", "Thread error: Thread size index out of definition range.")
            );
        }
        definedDiameter = diameters[nearestSize];
        sizeMismatch = nearestSize != ThreadSize.getValue();
    }
    else {
        const auto selection = threadManager.findNearestMinorThreadSize(
            ThreadType.getValue(),
            diameter,
            series,
            custom.pitch,
            truncated
        );
        if (!selection.definition || selection.sizeIndex < 0) {
            return new App::DocumentObjectExecReturn(QT_TRANSLATE_NOOP(
                "Exception",
                "Thread error: No thread definition found for the selected type."
            ));
        }
        definedDiameter = selection.minorDiameter;
        sizeMismatch = selection.sizeIndex != ThreadSize.getValue();
        pitchMismatch = !custom.pitch && selection.pitchIndex != ThreadSizePitch.getValue();
    }

    if (ModelThread.getValue() && !threadUtils.isConicalFace(LateralFace)
        && (sizeMismatch || pitchMismatch
            || std::abs(diameter - definedDiameter) > supportDiameterTolerance)) {
        std::string msg = std::string("Thread error: Selected ")
            + (IsInternal.getValue() ? "internal" : "external")
            + " thread does not match the support diameter "
            + ThreadManager::formatTrimmedDecimal(diameter, 7) + " mm.";
        try {
            const ThreadManager::ResolvedThreadSelection selection
                = threadManager.resolveThreadSelection(
                    ThreadType.getValue(),
                    ThreadSize.getValue(),
                    ThreadSizePitch.getValue(),
                    series,
                    custom
                );
            const double supportDiameter = threadManager.getSupportDiameter(
                selection,
                IsInternal.getValue(),
                truncated
            );
            msg += " Try " + ThreadManager::formatTrimmedDecimal(supportDiameter, 7) + " mm.";
        }
        catch (const Base::Exception&) {
        }
        return new App::DocumentObjectExecReturn(msg.c_str());
    }

    const double conicalAngle = threadUtils.getConicalAngle(LateralFace);

    try {
        double cylinderHeight = 0.0;
        double projStart = 0.0;
        const ThreadExtent extent = resolveThreadExtent(base, cylinderHeight, projStart);
        const gp_Pnt startPoint = extent.origin;
        const double length = extent.length;
        const gp_Vec zDir(extent.direction);
        const gp_Vec xDir = threadUtils.computePerpendicular(zDir);

        const gp_Dir axisDir(zDir);
        const gp_Pnt faceStart = threadUtils.getPointFromFace(LateralFace, axisDir, false);

        if (projStart < -Precision::Confusion()) {
            return new App::DocumentObjectExecReturn(QT_TRANSLATE_NOOP(
                "Exception",
                "Thread error: Start point is above the top of the cylinder face"
            ));
        }


        if (ModelThread.getValue()) {
            const double selectedPitch = getThreadPitch();
            if (selectedPitch <= Precision::Confusion()) {
                return new App::DocumentObjectExecReturn(
                    QT_TRANSLATE_NOOP("Exception", "Thread error: Invalid thread pitch")
                );
            }

            const double usefulThreadLength = length - selectedPitch;
            if (usefulThreadLength <= Precision::Confusion()) {
                return new App::DocumentObjectExecReturn(QT_TRANSLATE_NOOP(
                    "Exception",
                    "Thread error: Thread depth must be greater than the selected pitch"
                ));
            }

            std::optional<double> externalMinorDiameter;
            const bool conicalSupport = threadUtils.isConicalFace(LateralFace);
            const double faceSlope = conicalSupport ? std::tan(conicalAngle) : 0.0;
            const double supportEndRadius = diameter / 2.0 + length * faceSlope;
            if (!std::isfinite(supportEndRadius) || supportEndRadius <= Precision::Confusion()) {
                throw Base::ValueError(
                    QT_TRANSLATE_NOOP("Exception", "Thread error: Requested depth reaches the cone apex or has an invalid support radius")
                );
            }
            double supportDiameter = diameter;
            if (!IsInternal.getValue()) {
                externalMinorDiameter = threadManager.getMinorDiameter(
                    ThreadType.getValue(),
                    ThreadSize.getValue(),
                    ThreadSizePitch.getValue(),
                    series,
                    custom
                );
                supportDiameter = *externalMinorDiameter;
            }
            const ThreadManager::ResolvedThreadSelection selection
                = threadManager.resolveThreadSelection(
                    ThreadType.getValue(),
                    ThreadSize.getValue(),
                    ThreadSizePitch.getValue(),
                    series,
                    custom
                );
            ThreadUtils::ThreadParameters params;
            params.selection = selection;
            params.isInternal = IsInternal.getValue();
            params.truncated = truncated;
            params.clearance = computeClearance(selection.pitch);
            params.usefulLength = usefulThreadLength;
            params.faceSlope = faceSlope;
            threadUtils.getThreadEndTrims(params, supportDiameter, true);
            const std::string depthType(DepthType.getValueAsString());
            const bool limitInternalToolToFace = IsInternal.getValue()
                && (depthType == "Dimension" || depthType == "ThroughAll");
            const bool limitToolToFace = depthType == "Dimension" || depthType == "ThroughAll";
            double trimmingStart = 0.0;
            double trimmingEnd = length;
            if (limitToolToFace) {
                trimmingStart = std::max(trimmingStart, -projStart);
                trimmingEnd = std::min(trimmingEnd, cylinderHeight - projStart);
            }
            if (trimmingEnd - trimmingStart <= Precision::Confusion()) {
                throw Base::ValueError(QT_TRANSLATE_NOOP(
                    "Exception",
                    "Thread error: Thread depth does not overlap the selected face"
                ));
            }
            const double entranceExtension = limitInternalToolToFace && StartPlane.getValue() == nullptr
                ? selectedPitch
                : 0.0;
            const double generatedThreadLength = usefulThreadLength + params.nearTrim
                + params.farTrim + entranceExtension;

            if (!IsInternal.getValue()) {

                const double majorDiameter = diameter + 2.0 * trimmingStart * faceSlope;
                const double minorDiameter = *externalMinorDiameter
                    + 2.0 * trimmingStart * faceSlope;

                base = threadUtils.reduceExternalThreadBase(
                    base,
                    LateralFace,
                    majorDiameter,
                    minorDiameter,
                    trimmingEnd - trimmingStart,
                    startPoint.Translated(zDir * trimmingStart)
                );
            }


            const gp_Ax2 axis(gp_Pnt(0.0, 0.0, 0.0), gp_Dir(zDir), gp_Dir(xDir));
            TopoDS_Shape thread = threadUtils.makeThread(
                axis,
                generatedThreadLength,
                ThreadDirection.getValue(),
                params
            );

            gp_Vec zDirUnit = zDir;
            zDirUnit.Normalize();
            const gp_Pnt bottomPoint = startPoint.Translated(
                zDirUnit * (usefulThreadLength + params.farTrim)
            );

            const double projBottom = gp_Vec(faceStart, bottomPoint).Dot(gp_Vec(axisDir));

            if (projBottom
                > cylinderHeight - selectedPitch + params.farTrim + Precision::Confusion()) {
                return new App::DocumentObjectExecReturn(QT_TRANSLATE_NOOP(
                    "Exception",
                    "Thread error: Thread bottom point is below the base of the cylinder face"
                ));
            }

            gp_Trsf translation;
            translation.SetTranslation(gp_Pnt(0.0, 0.0, 0.0), bottomPoint);
            const TopLoc_Location locTrans(translation);
            thread.Move(locTrans);

            if (thread.IsNull()) {
                return new App::DocumentObjectExecReturn(
                    QT_TRANSLATE_NOOP("Exception", "Thread error: Resulting shape is empty")
                );
            }


            thread = threadUtils.trimThreadEnds(
                thread,
                gp_Ax1(startPoint, gp_Dir(zDirUnit)),
                trimmingStart,
                trimmingEnd,
                selectedPitch
            );

            const Part::TopoShape protoThread(thread);

            if (base.isNull()) {
                Shape.setValue(protoThread);
                AddSubShape.setValue(protoThread);
                return App::DocumentObject::StdReturn;
            }

            const char* maker;
            switch (getAddSubType()) {
                case Additive:
                    maker = Part::OpCodes::Fuse;
                    break;
                default:
                    maker = Part::OpCodes::Cut;
            }

            Part::TopoShape result;
            try {
                result.makeElementBoolean(maker, {base, protoThread}, nullptr, FuzzyTolerance.getValue());
                result = getSolid(result);
            }
            catch (const Standard_Failure&) {
                return new App::DocumentObjectExecReturn(
                    QT_TRANSLATE_NOOP("Exception", "Thread error: boolean operation failed")
                );
            }
            catch (const Base::Exception& e) {
                return new App::DocumentObjectExecReturn(e.what());
            }

            result = refineShapeIfActive(result);

            if (!isSingleSolidRuleSatisfied(result.getShape())) {
                return new App::DocumentObjectExecReturn(QT_TRANSLATE_NOOP(
                    "Exception",
                    "Result has multiple solids: enable 'Allow Compound' in the active body."
                ));
            }

            if (!IsInternal.getValue()) {
                reducedBasePreviewShape = base;
            }
            this->Shape.setValue(result);
            AddSubShape.setValue(protoThread);
        }
        else {
            this->positionByBaseFeature();
            this->Shape.setValue(base);
        }

        return App::DocumentObject::StdReturn;
    }
    catch (const Standard_Failure& e) {
        return new App::DocumentObjectExecReturn(e.GetMessageString());
    }
    catch (const Base::Exception& e) {
        return new App::DocumentObjectExecReturn(e.what());
    }

    return App::DocumentObject::StdReturn;
}
catch (const Base::Exception& e) {
    return new App::DocumentObjectExecReturn(e.what());
}
catch (const Standard_Failure& e) {
    return new App::DocumentObjectExecReturn(e.GetMessageString());
}
catch (const std::exception& e) {
    return new App::DocumentObjectExecReturn(e.what());
}

const Part::TopoShape& Thread::getReducedBasePreviewShape() const
{
    return reducedBasePreviewShape;
}

void Thread::updatePreviewShape()
{
    if (!ModelThread.getValue() || AddSubShape.getShape().isNull()) {
        PreviewShape.setValue(Part::TopoShape());
        return;
    }

    FeatureAddSub::updatePreviewShape();
}

void Thread::onDocumentRestored()
{
    try {
        const std::vector<std::string> names = threadManager.getThreadTypeNameEnums();
        if (names != ThreadTypeName.getEnumVector()) {
            ThreadTypeName.setEnums(names);
        }

        const std::vector<std::string> ids = threadManager.getThreadTypeEnums();
        if (ids != ThreadType.getEnumVector() && ThreadType.isValid()) {
            const std::string savedId = ThreadType.getValueAsString();
            if (std::find(ids.begin(), ids.end(), savedId) != ids.end()) {
                const std::string savedPitch = ThreadSizePitch.isValid()
                    ? ThreadSizePitch.getValueAsString()
                    : std::string();
                ThreadType.setEnums(ids);
                if (!savedPitch.empty() && ThreadSizePitch.isPartOf(savedPitch.c_str())) {
                    ThreadSizePitch.setValue(savedPitch.c_str());
                }
            }
        }
        syncThreadTypeName();
    }
    catch (const Base::Exception& e) {
        Base::Console().warning("Thread::onDocumentRestored: %s\n", e.what());
    }

    if (ThreadType.isValid() && ThreadSize.isValid()) {
        try {
            const auto labels = threadManager.getThreadDiameterLabels(ThreadType.getValue());
            const auto saved = ThreadSize.getEnumVector();
            if (labels != saved && labels.size() == saved.size()) {
                const long index = ThreadSize.getValue();
                ThreadSize.setEnums(labels);
                ThreadSize.setValue(index);
            }
        }
        catch (const Base::Exception& e) {
            Base::Console().warning("Thread::onDocumentRestored: %s\n", e.what());
        }
    }

    const ThreadDefinition& threadDefinition = threadManager.getThreadDefinition(ThreadType);

    if (!threadDefinition.id.empty()) {
        try {
            const auto& series = threadDefinition.seriesNames;
            if (series != ThreadSeries.getEnumVector()) {
                const std::string pitch = ThreadSizePitch.getValueAsString();
                ThreadSeries.setEnums(series);
                ThreadSizePitch.setValue(pitch.c_str());
            }
        }
        catch (const Base::Exception& e) {
            Base::Console().warning("Thread::onDocumentRestored: %s\n", e.what());
        }
    }

    try {
        updateThreadClasses();
        updateProperties();
    }
    catch (const Base::Exception& e) {
        Base::Console().warning("Thread::onDocumentRestored: %s\n", e.what());
    }
    updateThreadDesignation();
    DressUp::onDocumentRestored();
}

bool Thread::isThreadTruncated() const
{
    return ThreadTruncated.getValue() && !ThreadTruncated.isReadOnly();
}

bool Thread::threadTypeMatchesFace(int threadType) const
{
    if (LateralFace.getValue() == nullptr) {
        return true;
    }

    bool isConical = false;
    try {
        isConical = threadUtils.isConicalFace(LateralFace);
    }
    catch (const Base::Exception&) {
        return true;
    }
    catch (const Standard_Failure&) {
        return true;
    }

    const auto* def = threadManager.findThreadDefinition(threadType);
    if (!def) {
        return true;
    }
    if (!IsInternal.getValue() && def->isInternalOnly) {
        return false;
    }
    if (IsInternal.getValue() && def->isExternalOnly) {
        return false;
    }
    return isConical == def->isConical;
}

void Thread::updateThreadClasses()
{
    std::vector<std::string> classes {"None"};
    const bool isNone = !ThreadType.isValid()
        || std::string(ThreadType.getValueAsString()) == "None";
    if (!isNone) {
        classes = threadManager.getThreadClasses(ThreadType.getValue(), IsInternal.getValue());
    }

    if (classes != ThreadClass.getEnumVector()) {
        ThreadClass.setEnums(classes);
    }
    ThreadClass.setReadOnly(isNone || classes.size() <= 1);
}

void Thread::syncThreadTypeName()
{
    if (!ThreadType.isValid()) {
        return;
    }
    const long index = ThreadType.getValue();
    if (index >= 0 && static_cast<size_t>(index) < ThreadTypeName.getEnumVector().size()
        && (!ThreadTypeName.isValid() || ThreadTypeName.getValue() != index)) {
        ThreadTypeName.setValue(index);
    }
}

void Thread::updateThreadDesignation()
{
    std::string designation = "---";
    if (ThreadType.isValid() && ThreadSize.isValid() && ThreadSizePitch.isValid()) {
        const std::string threadClass = ThreadClass.isValid() ? ThreadClass.getValueAsString()
                                                              : "";
        try {
            const ThreadManager::ResolvedThreadSelection selection
                = threadManager.resolveThreadSelection(
                    ThreadType.getValue(),
                    ThreadSize.getValue(),
                    ThreadSizePitch.getValue(),
                    getThreadSeriesName(),
                    getCustomThreadValues()
                );
            designation = threadManager.getThreadDesignations(
                selection,
                ThreadDirection.getValue() == 1,
                threadClass,
                isThreadTruncated()
            );
        }
        catch (const Base::Exception&) {
        }
    }

    if (designation != ThreadDesignation.getValue()) {
        ThreadDesignation.setValue(designation);
    }
}

std::string Thread::getThreadSeriesName() const
{
    return ThreadSeries.isValid() ? std::string(ThreadSeries.getValueAsString()) : std::string();
}

double Thread::computeClearance(const double pitch) const
{
    if (UseCustomThreadClearance.getValue()) {
        return CustomThreadClearance.getValue() / 2.0;
    }
    return threadManager.getThreadClassClearance(pitch, ThreadClass) / 2.0;
}

CustomThreadValues Thread::getCustomThreadValues() const
{
    CustomThreadValues custom;
    const bool customSize = UseCustomThreadSize.getValue() && !CustomThreadSize.isReadOnly();
    if ((UseCustomThreadPitch.getValue() || customSize) && !CustomThreadPitch.isReadOnly()) {
        custom.pitch = CustomThreadPitch.getValue();
    }
    if (customSize) {
        custom.size = CustomThreadSize.getValue();
    }
    return custom;
}

void Thread::updateThreadSeries()
{
    std::vector<std::string> series;
    std::vector<std::string> seriesForSize;
    if (ThreadType.isValid()) {
        if (const auto* def = threadManager.findThreadDefinition(ThreadType.getValue())) {
            series = def->seriesNames;
        }
        if (ThreadSize.isValid()) {
            seriesForSize
                = threadManager.getThreadSeriesForSize(ThreadType.getValue(), ThreadSize.getValue());
        }
    }

    const std::string current = getThreadSeriesName();
    if (series != ThreadSeries.getEnumVector()) {
        ThreadSeries.setEnums(series);
    }
    if (series.empty()) {
        return;
    }

    std::string wanted = current;
    if (!seriesForSize.empty()
        && std::find(seriesForSize.begin(), seriesForSize.end(), wanted) == seriesForSize.end()) {
        wanted = seriesForSize.front();
    }
    if (std::find(series.begin(), series.end(), wanted) == series.end()) {
        wanted = series.front();
    }
    if (wanted != getThreadSeriesName()) {
        ThreadSeries.setValue(wanted.c_str());
    }
}

void Thread::updateThreadSizePitches()
{
    if (!ThreadType.isValid() || !ThreadSize.isValid()) {
        ThreadSizePitch.setEnums(std::vector<std::string> {});
        return;
    }
    ThreadSizePitch.setEnums(threadManager.getThreadPitches(
        ThreadType.getValue(),
        ThreadSize.getValue(),
        getThreadSeriesName()
    ));
    if (ThreadSizePitch.hasEnums()) {
        ThreadSizePitch.setValue(0L);
    }
}

void Thread::updateProperties()
{
    const ThreadDefinition& threadDefinition = threadManager.getThreadDefinition(ThreadType);
    const bool pitchAllowed = threadDefinition.customPitch;
    const bool sizeAllowed = pitchAllowed && threadDefinition.customSize;
    ThreadSizePitch.setReadOnly(!threadDefinition.pitchSelectable);
    ThreadDirection.setReadOnly(!threadDefinition.allowsLeftHand);
    UseCustomThreadPitch.setReadOnly(!pitchAllowed);
    CustomThreadPitch.setReadOnly(!pitchAllowed);
    UseCustomThreadSize.setReadOnly(!sizeAllowed);
    CustomThreadSize.setReadOnly(!sizeAllowed);
    ThreadTruncated.setReadOnly(!threadDefinition.supportsTruncation());
}

void Thread::roundCustomThreadSize()
{
    if (!UseCustomThreadSize.getValue() || CustomThreadSize.isReadOnly()) {
        return;
    }
    try {
        const double size = CustomThreadSize.getValue();
        const double rounded = threadManager.roundCustomThreadSize(ThreadType.getValue(), size);
        if (std::abs(rounded - size) > Precision::Confusion()) {
            CustomThreadSize.setValue(rounded);
        }
    }
    catch (const Base::Exception& e) {
        Base::Console().warning("Thread: %s\n", e.what());
    }
}

void Thread::seedCustomThreadValues()
{
    if (!ThreadType.isValid() || !ThreadSize.isValid()) {
        return;
    }
    try {
        const bool wantsPitch = UseCustomThreadPitch.getValue() || UseCustomThreadSize.getValue();
        if (wantsPitch && CustomThreadPitch.getValue() <= 0.0) {
            const double pitch = threadManager.getThreadPitch(
                ThreadType.getValue(),
                ThreadSize.getValue(),
                ThreadSizePitch.getValue(),
                getThreadSeriesName()
            );
            if (pitch > 0.0) {
                CustomThreadPitch.setValue(pitch);
            }
        }
        if (UseCustomThreadSize.getValue() && CustomThreadSize.getValue() <= 0.0) {
            const auto diameters = threadManager.getThreadDiameterValues(ThreadType.getValue());
            const long size = ThreadSize.getValue();
            if (size >= 0 && static_cast<size_t>(size) < diameters.size()) {
                CustomThreadSize.setValue(diameters[size]);
            }
        }
    }
    catch (const Base::Exception& e) {
        Base::Console().warning("Thread: %s\n", e.what());
    }
}

void Thread::onChanged(const App::Property* prop)
try {
    if (isRestoring()
        && (prop == &ThreadType || prop == &IsInternal || prop == &ThreadSize
            || prop == &ThreadSeries)) {
        DressUp::onChanged(prop);
        return;
    }

    if (prop == &ThreadType || prop == &IsInternal) {
        if (ThreadType.isValid()) {
            if (prop == &ThreadType) {
                ThreadSize.setEnums(threadManager.getThreadDiameterLabels(ThreadType.getValue()));
                if (!ThreadSize.isValid() && ThreadSize.hasEnums()) {
                    ThreadSize.setValue(0L);
                }
                updateThreadSeries();
                updateThreadSizePitches();
                updateProperties();
                ThreadTruncated.setValue(
                    threadManager.getThreadDefinition(ThreadType).truncatedDefault
                );
                roundCustomThreadSize();
                syncThreadTypeName();
            }

            updateThreadClasses();
            if (ThreadDirection.isReadOnly() && ThreadDirection.isValid()
                && ThreadDirection.getValue() != 0) {
                ThreadDirection.setValue(0L);
            }
            updateThreadDesignation();
        }
        else {
            ThreadSize.setEnums(std::vector<std::string> {});
            ThreadSeries.setEnums(std::vector<std::string> {});
            ThreadSizePitch.setEnums(std::vector<std::string> {});
            updateThreadClasses();
            updateProperties();
            ThreadDesignation.setValue("---");
        }
    }
    else if (prop == &ThreadSize) {
        if (ThreadType.isValid() && ThreadSize.isValid()) {
            updateThreadSeries();
            updateThreadSizePitches();
            updateThreadDesignation();
        }
        else {
            ThreadSizePitch.setEnums(std::vector<std::string> {});
            ThreadDesignation.setValue("---");
        }
    }
    else if (prop == &ThreadSeries) {
        updateThreadSizePitches();
        updateThreadDesignation();
    }
    else if (prop == &ThreadTypeName) {
        if (!isRestoring() && ThreadTypeName.isValid()) {
            const long index = ThreadTypeName.getValue();
            if (static_cast<size_t>(index) < ThreadType.getEnumVector().size()
                && (!ThreadType.isValid() || ThreadType.getValue() != index)) {
                ThreadType.setValue(index);
            }
        }
    }
    else if (prop == &UseCustomThreadPitch || prop == &UseCustomThreadSize) {
        if (!isRestoring()) {
            seedCustomThreadValues();
            roundCustomThreadSize();
        }
        updateThreadDesignation();
    }
    else if (prop == &CustomThreadPitch || prop == &CustomThreadSize) {
        if (prop == &CustomThreadSize && !isRestoring()) {
            roundCustomThreadSize();
        }
        updateThreadDesignation();
    }
    else if (prop == &ThreadSizePitch || prop == &ThreadDirection || prop == &ThreadClass
             || prop == &ThreadTruncated) {
        updateThreadDesignation();
    }
    else if (prop == &LateralFace || prop == &StartPlane) {
        App::DocumentObject* faceObj = LateralFace.getValue();
        if (isRestoring() || isRemoving() || !faceObj || !faceObj->getNameInDocument()) {
            DressUp::onChanged(prop);
            return;
        }

        if (auto* const res = threadUtils.validateParameters(LateralFace);
            res != App::DocumentObject::StdReturn) {
            delete res;
            DressUp::onChanged(prop);
            return;
        }

        const double diameter = threadUtils.getLateralFaceDiameter(LateralFace, StartPlane);
        if (diameter <= 0.0) {
            DressUp::onChanged(prop);
            return;
        }

        Diameter.setValue(diameter);

        const Part::TopoShape base = getBaseTopoShape(true);
        if (base.isNull()) {
            DressUp::onChanged(prop);
            return;
        }
        const bool isInternal = threadUtils.isInternalFace(LateralFace, base.getShape());

        IsInternal.setValue(isInternal);

        const CustomThreadValues custom = getCustomThreadValues();
        const bool truncated = isThreadTruncated();
        if (custom.size) {
            const double size = IsInternal.getValue()
                ? threadManager.getMajorDiameterForMinor(
                      ThreadType.getValue(),
                      diameter,
                      *custom.pitch,
                      truncated
                  )
                : diameter;
            if (std::abs(size - CustomThreadSize.getValue()) > Precision::Confusion()) {
                CustomThreadSize.setValue(size);
            }
            DressUp::onChanged(prop);
            return;
        }

        int nearestSize = -1;
        int nearestPitch = -1;
        if (!IsInternal.getValue()) {
            nearestSize = threadManager.findNearestThreadSize(ThreadType.getValue(), diameter);
        }
        else {
            const auto selection = threadManager.findNearestMinorThreadSize(
                ThreadType.getValue(),
                diameter,
                getThreadSeriesName(),
                custom.pitch,
                truncated
            );
            if (selection.definition) {
                nearestSize = selection.sizeIndex;
                nearestPitch = selection.pitchIndex;
            }
        }

        const auto sizes = threadManager.getThreadDiameterValues(ThreadType.getValue());
        if (nearestSize >= 0 && static_cast<size_t>(nearestSize) < sizes.size()
            && nearestSize != ThreadSize.getValue()) {
            ThreadSize.setValue(nearestSize);
        }
        if (nearestPitch >= 0 && ThreadSize.isValid()) {
            const auto pitches = threadManager.getThreadPitches(
                ThreadType.getValue(),
                ThreadSize.getValue(),
                getThreadSeriesName()
            );
            if (static_cast<size_t>(nearestPitch) < pitches.size()
                && nearestPitch != ThreadSizePitch.getValue()) {
                ThreadSizePitch.setValue(nearestPitch);
            }
        }
    }

    DressUp::onChanged(prop);
}
catch (const Base::Exception& e) {
    Base::Console().warning("Thread::onChanged: %s\n", e.what());
    DressUp::onChanged(prop);
}
catch (const Standard_Failure& e) {
    Base::Console().warning("Thread::onChanged: %s\n", e.GetMessageString());
    DressUp::onChanged(prop);
}
catch (const std::exception& e) {
    Base::Console().warning("Thread::onChanged: %s\n", e.what());
    DressUp::onChanged(prop);
}

double Thread::getThreadPitch() const
{
    return threadManager.getThreadPitch(
        ThreadType.getValue(),
        ThreadSize.getValue(),
        ThreadSizePitch.getValue(),
        getThreadSeriesName(),
        getCustomThreadValues()
    );
}

std::optional<gp_Dir> Thread::getThreadNormal() const
{
    try {
        gp_Vec zDir = threadUtils.getThreadZAxis(LateralFace);
        if (zDir.Magnitude() < Precision::Confusion()) {
            return std::nullopt;
        }
        zDir.Normalize();
        return gp_Dir(zDir);
    }
    catch (const Standard_Failure&) {
        return std::nullopt;
    }
    catch (const Base::Exception&) {
        return std::nullopt;
    }
}

}  // namespace PartDesign

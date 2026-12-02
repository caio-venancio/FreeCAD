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
#include <numeric>
#include <numbers>
#include <limits>
#include <vector>

#include <QObject>

#include <BRep_Tool.hxx>
#include <BRepTools.hxx>
#include <BRepAdaptor_Surface.hxx>
#include <BRepBndLib.hxx>
#include <Geom_ConicalSurface.hxx>
#include <Geom_CylindricalSurface.hxx>
#include <Geom_Plane.hxx>
#include <Geom_Surface.hxx>
#include <Geom_TrimmedCurve.hxx>
#include <GeomAPI_IntCS.hxx>
#include <GeomAbs_SurfaceType.hxx>
#include <gp_Circ.hxx>
#include <gp_Cone.hxx>
#include <gp_Cylinder.hxx>
#include <gp_Dir.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Face.hxx>
#include <TopoDS_Vertex.hxx>
#include <TopoDS_Wire.hxx>
#include <BRepBuilderAPI_MakeWire.hxx>
#include <BRepBuilderAPI_MakeEdge.hxx>
#include <BRepBuilderAPI_MakeFace.hxx>
#include <BRepBuilderAPI_MakeVertex.hxx>
#include <BRepBuilderAPI_Transform.hxx>
#include <gp_Ax3.hxx>
#include <BRepTools_WireExplorer.hxx>
#include <GC_MakeArcOfCircle.hxx>
#include <BRepBuilderAPI_MakeSolid.hxx>
#include <BRepClass3d_SolidClassifier.hxx>
#include <BRepAlgoAPI_Cut.hxx>
#include <BRepPrimAPI_MakeCylinder.hxx>
#include <BRepPrimAPI_MakeCone.hxx>
#include <BRepAlgoAPI_Common.hxx>
#include <BRepAdaptor_Curve.hxx>
#include <IntCurvesFace_ShapeIntersector.hxx>
#include <Standard_Failure.hxx>
#include <GeomAPI_ExtremaCurveCurve.hxx>
#include <Geom_Line.hxx>
#include <GeomAdaptor_Curve.hxx>
#include <Precision.hxx>

#include <App/PropertyLinks.h>
#include <App/DocumentObject.h>
#include <Mod/Part/App/TopoShape.h>
#include <Mod/Part/App/TopoShapeOpCode.h>
#include <Mod/Part/App/FaceMakerCheese.h>
#include <Mod/Part/App/Tools.h>
#include <Base/Tools.h>
#include <Base/Console.h>
#include <App/PropertyGeo.h>

#include "Feature.h"
#include "ThreadUtils.h"

using namespace PartDesign;

namespace
{

constexpr bool useExtendedWhitworthRoot = true;
}  // namespace

const char* ThreadUtils::ThreadClass_None_Enums[] = {"None", nullptr};

const char* ThreadUtils::ThreadDirectionEnums[] = {"Right", "Left", nullptr};


const char* ThreadUtils::DepthTypeEnums[]
    = {"Dimension", "ThroughAll", "UpToGeometry", "UpToFirst", nullptr};

std::optional<Part::TopoShape> ThreadUtils::prepareThreadProfile(
    const ThreadManager::ResolvedThreadSelection& selection,
    bool isInternalThread,
    bool truncated,
    double majorRadius,
    const gp_Vec& xDir,
    const gp_Vec& zDir
) const
{
    const ThreadDefinition& definition = *selection.definition;

    const ThreadDefinition::Profile* profile
        = ThreadManager::selectThreadProfile(definition, isInternalThread, truncated);

    if (!profile) {
        return std::nullopt;
    }

    if (selection.pitch <= Precision::Confusion()) {
        throw Base::ValueError(
            QT_TRANSLATE_NOOP("Exception", "Thread pitch must be greater than zero")
        );
    }
    if (xDir.Magnitude() <= Precision::Confusion() || zDir.Magnitude() <= Precision::Confusion()) {
        throw Base::ValueError(
            QT_TRANSLATE_NOOP("Exception", "Thread profile directions must be non-zero")
        );
    }

    const gp_Dir radialDirection(xDir);
    const gp_Dir axialDirection(zDir);
    if (std::abs(radialDirection.Dot(axialDirection)) > Precision::Angular()) {
        throw Base::ValueError(
            QT_TRANSLATE_NOOP("Exception", "Thread profile directions must be perpendicular")
        );
    }
    const gp_Dir normalDirection(radialDirection.Crossed(axialDirection));

    const double pitch = selection.pitch;
    gp_Trsf transform;
    transform.SetValues(
        pitch * radialDirection.X(),
        pitch * axialDirection.X(),
        pitch * normalDirection.X(),
        majorRadius * radialDirection.X(),
        pitch * radialDirection.Y(),
        pitch * axialDirection.Y(),
        pitch * normalDirection.Y(),
        majorRadius * radialDirection.Y(),
        pitch * radialDirection.Z(),
        pitch * axialDirection.Z(),
        pitch * normalDirection.Z(),
        majorRadius * radialDirection.Z()
    );

    Part::TopoShape transformed;
    transformed.makeElementTransform(profile->wire, transform, nullptr, Part::CopyType::copy);
    if (transformed.isNull() || transformed.shapeType() != TopAbs_WIRE || !transformed.isValid()
        || !transformed.isClosed()) {
        throw Base::CADKernelError(
            QT_TRANSLATE_NOOP("Exception", "Thread profile transformation failed")
        );
    }

    return transformed;
}

enum class FaceType
{
    Invalid,
    Cylinder,
    Cone
};

static FaceType getFaceType(const TopoDS_Face& face)
{
    if (face.IsNull()) {
        return FaceType::Invalid;
    }

    BRepAdaptor_Surface surface(face);

    switch (surface.GetType()) {
        case GeomAbs_Cylinder:
            return FaceType::Cylinder;

        case GeomAbs_Cone:
            return FaceType::Cone;

        default:
            return FaceType::Invalid;
    }
}

static gp_Pnt toPnt(const gp_Vec& dir)
{
    return {dir.X(), dir.Y(), dir.Z()};
}

void ThreadUtils::rotateToNormal(
    const gp_Dir& helixAxis,
    const gp_Dir& normalAxis,
    TopoDS_Shape& helixShape
) const
{
    const auto getRotationAxis =
        [](const gp_Dir& dir1, const gp_Dir& dir2, gp_Dir& dir3, double& angle) {
            if (dir1.IsEqual(dir2, Precision::Angular())) {
                return false;
            }

            angle = acos(dir1 * dir2);
            if (dir1.IsOpposite(dir2, Precision::Angular())) {
                gp_XYZ xyz(dir1.XYZ());
                if (fabs(xyz.X()) <= fabs(xyz.Y()) && fabs(xyz.X()) <= fabs(xyz.Z())) {
                    xyz.SetX(1.0);
                }
                else if (fabs(xyz.Y()) <= fabs(xyz.X()) && fabs(xyz.Y()) <= fabs(xyz.Z())) {
                    xyz.SetY(1.0);
                }
                else {
                    xyz.SetZ(1.0);
                }
                dir3 = dir1.Crossed(gp_Dir(xyz));
            }
            else {
                dir3 = dir1.Crossed(dir2);
            }
            return true;
        };
    double angle;
    gp_Dir rotAxis;
    if (getRotationAxis(helixAxis, normalAxis, rotAxis, angle)) {
        const gp_Pnt origin(0.0, 0.0, 0.0);
        gp_Trsf mov = helixShape.Location().Transformation();
        mov.SetRotation(gp_Ax1(origin, rotAxis), angle);
        const TopLoc_Location loc2(mov);
        helixShape.Move(loc2);
    }
}

Part::TopoShape ThreadUtils::makeLegacyThreadProfile(
    const std::string& threadType,
    double majorRadius,
    double pitch,
    const gp_Vec& xDir,
    const gp_Vec& zDir
) const
{
    constexpr double marginZ = 0.001;
    BRepBuilderAPI_MakeWire wireBuilder;

    if (ThreadManager::isWhitworthThread(threadType)) {
        const double height = 0.960491 * pitch;
        const double radius = 0.137329 * pitch;
        const double marginX = std::tan(Base::toRadians(62.5)) * marginZ;
        const double crestArcX = majorRadius - radius * 0.58284013094;

        const gp_Pnt p1 = toPnt((majorRadius - 5.0 * height / 6.0 + marginX) * xDir + marginZ * zDir);
        const gp_Pnt p2 = toPnt(crestArcX * xDir + 3.0 * pitch / 8.0 * zDir);
        const gp_Pnt crest = toPnt(majorRadius * xDir + pitch / 2.0 * zDir);
        const gp_Pnt p3 = toPnt(crestArcX * xDir + 5.0 * pitch / 8.0 * zDir);
        const gp_Pnt p4 = toPnt(
            (majorRadius - 5.0 * height / 6.0 + marginX) * xDir + (pitch - marginZ) * zDir
        );

        wireBuilder.Add(BRepBuilderAPI_MakeEdge(p1, p2).Edge());
        const Handle(Geom_TrimmedCurve) crestArc = GC_MakeArcOfCircle(p2, crest, p3).Value();
        wireBuilder.Add(BRepBuilderAPI_MakeEdge(crestArc).Edge());
        wireBuilder.Add(BRepBuilderAPI_MakeEdge(p3, p4).Edge());
        wireBuilder.Add(BRepBuilderAPI_MakeEdge(p4, p1).Edge());
    }
    else {
        const double height = std::sqrt(3.0) / 2.0 * pitch;
        const double profileDepth = 7.0 * height / 8.0;
        const double marginX = std::tan(Base::toRadians(60.0)) * marginZ;

        const gp_Pnt p1 = toPnt((majorRadius - profileDepth + marginX) * xDir + marginZ * zDir);
        const gp_Pnt p2 = toPnt(majorRadius * xDir + 7.0 * pitch / 16.0 * zDir);
        const gp_Pnt p3 = toPnt(majorRadius * xDir + 9.0 * pitch / 16.0 * zDir);
        const gp_Pnt p4 = toPnt(
            (majorRadius - profileDepth + marginX) * xDir + (pitch - marginZ) * zDir
        );

        wireBuilder.Add(BRepBuilderAPI_MakeEdge(p1, p2).Edge());
        if (threadType == "ISOTyre") {
            const gp_Pnt crest = toPnt((majorRadius + pitch / 32.0) * xDir + pitch / 2.0 * zDir);
            const Handle(Geom_TrimmedCurve) crestArc = GC_MakeArcOfCircle(p2, crest, p3).Value();
            wireBuilder.Add(BRepBuilderAPI_MakeEdge(crestArc).Edge());
        }
        else {
            wireBuilder.Add(BRepBuilderAPI_MakeEdge(p2, p3).Edge());
        }
        wireBuilder.Add(BRepBuilderAPI_MakeEdge(p3, p4).Edge());
        wireBuilder.Add(BRepBuilderAPI_MakeEdge(p4, p1).Edge());
    }

    wireBuilder.Build();
    if (!wireBuilder.IsDone()) {
        throw Base::CADKernelError(
            QT_TRANSLATE_NOOP("Exception", "Legacy thread profile could not be built")
        );
    }

    Part::TopoShape profile(wireBuilder.Wire());
    if (!profile.isValid() || !profile.isClosed()) {
        throw Base::CADKernelError(QT_TRANSLATE_NOOP("Exception", "Legacy thread profile is invalid"));
    }
    return profile;
}

Part::TopoShape ThreadUtils::makeExtendedWhitworthThreadProfile(
    double majorRadius,
    double pitch,
    const gp_Vec& xDir,
    const gp_Vec& zDir
) const
{
    constexpr double marginZ = 0.001;
    constexpr double tangentOffsetFactor = 0.58284013094;

    const double height = 0.960491 * pitch;
    const double arcRadius = 0.137329 * pitch;

    const double sharpRootRadius = majorRadius - 5.0 * height / 6.0;
    const double finishedRootRadius = majorRadius - 2.0 * height / 3.0;
    const double crestTangentRadius = majorRadius - arcRadius * tangentOffsetFactor;
    const double rootTangentRadius = finishedRootRadius + arcRadius * tangentOffsetFactor;
    const double rootCircleCenterRadius = finishedRootRadius + arcRadius;
    const double hiddenTailRadius = sharpRootRadius + std::tan(Base::toRadians(62.5)) * marginZ;

    if (hiddenTailRadius >= finishedRootRadius - Precision::Confusion()) {
        throw Base::ValueError(
            QT_TRANSLATE_NOOP("Exception", "Whitworth thread profile has no room for root overlap")
        );
    }

    const auto profilePoint = [&xDir, &zDir](double radius, double axial) {
        return toPnt(radius * xDir + axial * zDir);
    };

    const double rootTangentAngle = std::atan2(pitch / 8.0, rootTangentRadius - rootCircleCenterRadius);
    const double lowerRootMidAngle = (std::numbers::pi + rootTangentAngle) / 2.0;
    const double upperRootMidAngle = -lowerRootMidAngle;
    const auto rootArcPoint = [&](double centerAxial, double angle) {
        return profilePoint(
            rootCircleCenterRadius + arcRadius * std::cos(angle),
            centerAxial + arcRadius * std::sin(angle)
        );
    };

    const gp_Pnt rootStart = profilePoint(finishedRootRadius, 0.0);
    const gp_Pnt lowerRootMid = rootArcPoint(0.0, lowerRootMidAngle);
    const gp_Pnt lowerRootTangent = profilePoint(rootTangentRadius, pitch / 8.0);
    const gp_Pnt lowerCrestTangent = profilePoint(crestTangentRadius, 3.0 * pitch / 8.0);
    const gp_Pnt crest = profilePoint(majorRadius, pitch / 2.0);
    const gp_Pnt upperCrestTangent = profilePoint(crestTangentRadius, 5.0 * pitch / 8.0);
    const gp_Pnt upperRootTangent = profilePoint(rootTangentRadius, 7.0 * pitch / 8.0);
    const gp_Pnt upperRootMid = rootArcPoint(pitch, upperRootMidAngle);
    const gp_Pnt rootEnd = profilePoint(finishedRootRadius, pitch);
    const gp_Pnt hiddenTailEnd = profilePoint(hiddenTailRadius, pitch);
    const gp_Pnt hiddenTailStart = profilePoint(hiddenTailRadius, 0.0);

    BRepBuilderAPI_MakeWire wireBuilder;
    const Handle(Geom_TrimmedCurve)
        lowerRootArc = GC_MakeArcOfCircle(rootStart, lowerRootMid, lowerRootTangent).Value();
    wireBuilder.Add(BRepBuilderAPI_MakeEdge(lowerRootArc).Edge());
    wireBuilder.Add(BRepBuilderAPI_MakeEdge(lowerRootTangent, lowerCrestTangent).Edge());

    const Handle(Geom_TrimmedCurve)
        crestArc = GC_MakeArcOfCircle(lowerCrestTangent, crest, upperCrestTangent).Value();
    wireBuilder.Add(BRepBuilderAPI_MakeEdge(crestArc).Edge());
    wireBuilder.Add(BRepBuilderAPI_MakeEdge(upperCrestTangent, upperRootTangent).Edge());

    const Handle(Geom_TrimmedCurve)
        upperRootArc = GC_MakeArcOfCircle(upperRootTangent, upperRootMid, rootEnd).Value();
    wireBuilder.Add(BRepBuilderAPI_MakeEdge(upperRootArc).Edge());

    wireBuilder.Add(BRepBuilderAPI_MakeEdge(rootEnd, hiddenTailEnd).Edge());
    wireBuilder.Add(BRepBuilderAPI_MakeEdge(hiddenTailEnd, hiddenTailStart).Edge());
    wireBuilder.Add(BRepBuilderAPI_MakeEdge(hiddenTailStart, rootStart).Edge());
    wireBuilder.Build();

    if (!wireBuilder.IsDone()) {
        throw Base::CADKernelError(
            QT_TRANSLATE_NOOP("Exception", "Extended Whitworth thread profile could not be built")
        );
    }

    Part::TopoShape profile(wireBuilder.Wire());
    if (!profile.isValid() || !profile.isClosed()) {
        throw Base::CADKernelError(
            QT_TRANSLATE_NOOP("Exception", "Extended Whitworth thread profile is invalid")
        );
    }

    return profile;
}

ThreadUtils::ThreadEndTrims ThreadUtils::calculateThreadEndTrims(
    const TopoDS_Wire& normalizedProfile,
    double pitch,
    const NormalizedThreadSupport& nearSupport,
    const NormalizedThreadSupport& farSupport
)
{
    constexpr double halfPeriod = 0.5;

    if (pitch <= Precision::Confusion()) {
        throw Base::ValueError(
            QT_TRANSLATE_NOOP("Exception", "Thread pitch must be greater than zero")
        );
    }
    if (normalizedProfile.IsNull()) {
        throw Base::ValueError(QT_TRANSLATE_NOOP("Exception", "Thread profile must not be null"));
    }

    const Part::TopoShape profile(normalizedProfile);
    if (!profile.isValid() || !profile.isClosed()) {
        throw Base::ValueError(
            QT_TRANSLATE_NOOP("Exception", "Thread profile must be a valid closed wire")
        );
    }

    const Base::BoundBox3d bounds = profile.getBoundBox();
    const double normalizedTolerance
        = std::max(ThreadManager::threadDefinitionTolerance, Precision::Confusion() / pitch);
    if (std::abs(bounds.MinZ) > normalizedTolerance || std::abs(bounds.MaxZ) > normalizedTolerance
        || bounds.MinY < -normalizedTolerance || bounds.MaxY > 1.0 + normalizedTolerance) {
        throw Base::ValueError(QT_TRANSLATE_NOOP(
            "Exception",
            "Thread profile must be normalized in the XY plane with Y in the range 0..1"
        ));
    }

    const auto findIntersections = [&](const NormalizedThreadSupport& support) {
        if (!std::isfinite(support.xAtYZero) || !std::isfinite(support.slope)) {
            throw Base::ValueError(
                QT_TRANSLATE_NOOP("Exception", "Thread support line contains invalid values")
            );
        }

        const gp_Pln supportPlane(gp_Pnt(support.xAtYZero, 0.0, 0.0), gp_Dir(1.0, -support.slope, 0.0));
        const Handle(Geom_Plane) supportSurface = new Geom_Plane(supportPlane);
        std::vector<double> phases;

        for (BRepTools_WireExplorer explorer(normalizedProfile); explorer.More(); explorer.Next()) {
            Standard_Real firstParameter;
            Standard_Real lastParameter;
            const Handle(Geom_Curve)
                curve = BRep_Tool::Curve(explorer.Current(), firstParameter, lastParameter);
            if (curve.IsNull()) {
                continue;
            }

            const Handle(Geom_TrimmedCurve)
                trimmedCurve = new Geom_TrimmedCurve(curve, firstParameter, lastParameter);
            const GeomAPI_IntCS intersections(trimmedCurve, supportSurface);
            if (!intersections.IsDone()) {
                throw Base::CADKernelError(
                    QT_TRANSLATE_NOOP("Exception", "Thread profile/support intersection failed")
                );
            }
            if (intersections.NbSegments() > 0) {
                throw Base::ValueError(QT_TRANSLATE_NOOP(
                    "Exception",
                    "Thread profile is coincident with the support surface"
                ));
            }

            for (Standard_Integer pointIndex = 1; pointIndex <= intersections.NbPoints();
                 ++pointIndex) {
                const gp_Pnt point = intersections.Point(pointIndex);
                if (std::abs(point.Z()) <= normalizedTolerance && point.Y() >= -normalizedTolerance
                    && point.Y() <= 1.0 + normalizedTolerance) {
                    phases.push_back(std::clamp(point.Y(), 0.0, 1.0));
                }
            }
        }

        std::sort(phases.begin(), phases.end());
        phases.erase(
            std::unique(
                phases.begin(),
                phases.end(),
                [normalizedTolerance](double lhs, double rhs) {
                    return std::abs(lhs - rhs) <= normalizedTolerance;
                }
            ),
            phases.end()
        );
        return phases;
    };

    const std::vector<double> nearIntersections = findIntersections(nearSupport);
    const std::vector<double> farIntersections = findIntersections(farSupport);

    const auto nearIt = std::find_if(
        nearIntersections.begin(),
        nearIntersections.end(),
        [normalizedTolerance](double phase) {
            return phase > normalizedTolerance && phase < halfPeriod;
        }
    );
    const auto farIt = std::find_if(
        farIntersections.rbegin(),
        farIntersections.rend(),
        [normalizedTolerance](double phase) {
            return phase < 1.0 - normalizedTolerance && phase > halfPeriod;
        }
    );
    if (nearIt == nearIntersections.end() || farIt == farIntersections.rend()) {
        throw Base::ValueError(QT_TRANSLATE_NOOP(
            "Exception",
            "Thread profile does not cross the support surface at both ends"
        ));
    }

    return {*nearIt * pitch, (1.0 - *farIt) * pitch};
}

static void validateThreadRadii(double firstRadius, double lastRadius)
{
    if (!std::isfinite(firstRadius) || !std::isfinite(lastRadius)
        || std::min(firstRadius, lastRadius) <= Precision::Confusion()) {
        throw Base::ValueError(QT_TRANSLATE_NOOP(
            "Exception",
            "Thread error: Thread geometry reaches the cone apex or contains an invalid radius"
        ));
    }
}

ThreadUtils::ThreadEndTrims ThreadUtils::getThreadEndTrims(
    int threadType,
    int sizeIndex,
    int pitchIndex,
    bool isInternalThread,
    double supportDiameter,
    double usefulThreadLength,
    double profileTaperSlope,
    bool useCustomThreadClearance,
    double customThreadClearance,
    App::PropertyEnumeration& threadClass,
    bool referenceAtStart,
    double supportTaperSlope,
    const std::string& series,
    const CustomThreadValues& custom,
    bool truncated
) const
{
    const ThreadManager::ResolvedThreadSelection selection
        = manager->resolveThreadSelection(threadType, sizeIndex, pitchIndex, series, custom);
    const ThreadDefinition& definition = *selection.definition;

    const ThreadDefinition::Profile* selectedProfile
        = ThreadManager::selectThreadProfile(definition, isInternalThread, truncated);

    if (!std::isfinite(supportDiameter) || !std::isfinite(usefulThreadLength)
        || !std::isfinite(supportTaperSlope) || supportDiameter <= Precision::Confusion()
        || usefulThreadLength <= Precision::Confusion()) {
        throw Base::ValueError(QT_TRANSLATE_NOOP(
            "Exception",
            "Thread support diameter and useful length must be greater than zero"
        ));
    }

    constexpr double referenceMajorRadius = 0.0;
    const gp_Vec radialDirection(1.0, 0.0, 0.0);
    const gp_Vec axialDirection(0.0, 1.0, 0.0);

    Part::TopoShape normalizedProfile;
    if (selectedProfile) {
        normalizedProfile = selectedProfile->wire;
    }
    else {
        Part::TopoShape physicalProfile;
        if (useExtendedWhitworthRoot && ThreadManager::isWhitworthThread(definition.id)) {
            physicalProfile = makeExtendedWhitworthThreadProfile(
                referenceMajorRadius,
                selection.pitch,
                radialDirection,
                axialDirection
            );
        }
        else {
            physicalProfile = makeLegacyThreadProfile(
                definition.id,
                referenceMajorRadius,
                selection.pitch,
                radialDirection,
                axialDirection
            );
        }

        gp_Trsf normalization;
        normalization.SetScale(gp_Pnt(0.0, 0.0, 0.0), 1.0 / selection.pitch);
        normalizedProfile
            .makeElementTransform(physicalProfile, normalization, nullptr, Part::CopyType::copy);
    }

    const double clearance = useCustomThreadClearance
        ? customThreadClearance / 2.0
        : manager->getThreadClassClearance(selection.pitch, threadClass) / 2.0;
    const double correctedMajorRadius = selection.majorDiameter / 2.0
        + (isInternalThread ? clearance : -clearance);
    const double supportRadius = supportDiameter / 2.0;
    const double taperSlope = profileTaperSlope;
    const double farMajorRadius = correctedMajorRadius
        - (referenceAtStart ? usefulThreadLength * taperSlope : 0.0);
    const double nearMajorRadius = farMajorRadius + usefulThreadLength * taperSlope;
    const double farSupportRadius = supportRadius + usefulThreadLength * supportTaperSlope;
    validateThreadRadii(nearMajorRadius, farMajorRadius);
    validateThreadRadii(supportRadius, farSupportRadius);
    const double farSupportOffset = (farSupportRadius - farMajorRadius) / selection.pitch;
    const double nearSupportOffset = (supportRadius - nearMajorRadius) / selection.pitch;

    const NormalizedThreadSupport nearSupport {nearSupportOffset, -taperSlope};
    const NormalizedThreadSupport farSupport {farSupportOffset, -taperSlope};
    return calculateThreadEndTrims(
        TopoDS::Wire(normalizedProfile.getShape()),
        selection.pitch,
        nearSupport,
        farSupport
    );
}


TopoDS_Shape ThreadUtils::makeThread(
    const gp_Vec& xDir,
    const gp_Vec& zDir,
    double length,
    const int threadType,  // TODO: change to ThreadTypeIndex
    const int threadSize,  // TODO: change to ThreadDiameterIndex
    const int threadPitch,
    const int leftHanded,
    App::PropertyEnumeration& threadClass,
    const bool isInternalThread,
    const double taperSlope,
    const bool useCustomThreadClearance,
    const double customThreadClearance,
    const double farEndTrim,
    const double usefulThreadLength,
    const std::string& series,
    const CustomThreadValues& custom,
    const bool truncated
)
{
    if (threadType < 0) {
        throw Base::IndexError(QT_TRANSLATE_NOOP("Exception", "Thread type out of range"));
    }


    // https://en.wikipedia.org/wiki/File:ISO_and_UTS_Thread_Dimensions.svg
    const std::vector<std::string> currentThreads = manager->getThreadTypeEnums();
    if (static_cast<size_t>(threadType) >= currentThreads.size()) {
        throw Base::IndexError(QT_TRANSLATE_NOOP("Exception", "Thread type out of range"));
    }

    const ThreadManager::ResolvedThreadSelection selection
        = manager->resolveThreadSelection(threadType, threadSize, threadPitch, series, custom);

    const std::string& currentThread = currentThreads[threadType];
    const int currentThreadTypeIndex = ThreadManager::threadTypeFromId(currentThread);
    double majorRadius = selection.majorDiameter / 2.0;
    const double pitch = selection.pitch;
    if (pitch <= Precision::Confusion()) {
        throw Base::ValueError(
            QT_TRANSLATE_NOOP("Exception", "Thread pitch must be greater than zero")
        );
    }

    double clearance;
    if (useCustomThreadClearance) {
        clearance = customThreadClearance / 2;
    }
    else {
        clearance = manager->getThreadClassClearance(pitch, threadClass) / 2;
    }

    double correctedMajorRadius;
    if (isInternalThread) {
        correctedMajorRadius = majorRadius + clearance;
    }
    else {
        correctedMajorRadius = majorRadius - clearance;
    }

    if (!std::isfinite(farEndTrim) || farEndTrim < 0.0) {
        throw Base::ValueError(
            QT_TRANSLATE_NOOP("Exception", "Thread far-end trim must not be negative")
        );
    }
    if (!std::isfinite(length) || length <= Precision::Confusion()
        || !std::isfinite(usefulThreadLength) || usefulThreadLength < 0.0
        || usefulThreadLength + farEndTrim > length + Precision::Confusion()) {
        throw Base::ValueError(
            QT_TRANSLATE_NOOP("Exception", "Thread error: Invalid generated or useful thread length")
        );
    }
    if (usefulThreadLength > 0.0) {
        const double nominalDepth = usefulThreadLength + pitch;
        validateThreadRadii(majorRadius, majorRadius - nominalDepth * taperSlope);
        validateThreadRadii(correctedMajorRadius, correctedMajorRadius - nominalDepth * taperSlope);
    }
    const double radialExtension = (usefulThreadLength + farEndTrim) * taperSlope;
    majorRadius -= radialExtension;
    correctedMajorRadius -= radialExtension;
    validateThreadRadii(majorRadius, majorRadius + length * taperSlope);
    validateThreadRadii(correctedMajorRadius, correctedMajorRadius + length * taperSlope);

    const std::string threadTypeStr = ThreadManager::ThreadTypeEnums[currentThreadTypeIndex];

    Part::TopoShape threadProfile;
    const auto preparedProfile = prepareThreadProfile(
        selection,
        isInternalThread,
        truncated,
        correctedMajorRadius,
        xDir,
        zDir
    );
    if (preparedProfile) {
        threadProfile = *preparedProfile;
    }
    else {
        if (ThreadManager::isWhitworthThread(threadTypeStr)) {

            if (useExtendedWhitworthRoot) {
                threadProfile
                    = makeExtendedWhitworthThreadProfile(correctedMajorRadius, pitch, xDir, zDir);
            }
            else {
                threadProfile
                    = makeLegacyThreadProfile(threadTypeStr, correctedMajorRadius, pitch, xDir, zDir);
            }
        }
        else {
            threadProfile
                = makeLegacyThreadProfile(threadTypeStr, correctedMajorRadius, pitch, xDir, zDir);
        }
    }
    const TopoDS_Wire threadWire = TopoDS::Wire(threadProfile.getShape());

    gp_Trsf profileToLocal;
    profileToLocal.SetTransformation(gp_Ax3(gp_Pnt(0.0, 0.0, 0.0), gp_Dir(zDir), gp_Dir(xDir)));
    const TopoDS_Shape localProfile
        = BRepBuilderAPI_Transform(threadWire, profileToLocal, true).Shape();
    Bnd_Box profileBounds;
    BRepBndLib::Add(localProfile, profileBounds);
    double minX, minY, minZ, maxX, maxY, maxZ;
    profileBounds.Get(minX, minY, minZ, maxX, maxY, maxZ);
    validateThreadRadii(minX, minX + length * taperSlope);

    const double threadDepth = length;
    const double helixLength = threadDepth;
    const double helixAngle = Base::toDegrees(std::atan(taperSlope));

    TopoDS_Shape helix
        = TopoShape().makeLongHelix(pitch, helixLength, majorRadius, helixAngle, leftHanded);

    const gp_Pnt origin(0.0, 0.0, 0.0);
    const gp_Dir helixAxis(0.0, 0.0, 1.0);
    const gp_Dir rotationAxis(1.0, 0.0, 0.0);

    gp_Trsf mov;
    mov.SetRotation(gp_Ax1(origin, rotationAxis), std::numbers::pi);
    const TopLoc_Location loc1(mov);
    helix.Move(loc1);

    rotateToNormal(helixAxis, zDir, helix);

    BRepOffsetAPI_MakePipeShell pipeShellBuilder(TopoDS::Wire(helix));
    pipeShellBuilder.SetTolerance(Precision::Confusion());
    pipeShellBuilder.SetTransitionMode(BRepBuilderAPI_Transformed);
    pipeShellBuilder.SetMode(true);
    pipeShellBuilder.Add(threadWire);
    if (!pipeShellBuilder.IsReady()) {
        throw Base::CADKernelError(QT_TRANSLATE_NOOP("Exception", "Error: Thread could not be built"));
    }
    const TopoDS_Shape shell = pipeShellBuilder.Shape();

    TopTools_ListOfShape simulatedSections;
    pipeShellBuilder.Simulate(2, simulatedSections);
    std::vector<TopoDS_Wire> frontWires, backWires;
    frontWires.push_back(TopoDS::Wire(simulatedSections.First()));
    backWires.push_back(TopoDS::Wire(simulatedSections.Last()));
    const TopoDS_Shape front = Part::FaceMakerCheese::makeFace(frontWires);
    const TopoDS_Shape back = Part::FaceMakerCheese::makeFace(backWires);

    BRepBuilderAPI_Sewing sewer;
    sewer.SetTolerance(Precision::Confusion());
    sewer.Add(front);
    sewer.Add(back);
    sewer.Add(shell);
    sewer.Perform();

    BRepBuilderAPI_MakeSolid solidBuilder;
    solidBuilder.Add(TopoDS::Shell(sewer.SewedShape()));
    if (!solidBuilder.IsDone()) {
        throw Base::CADKernelError(QT_TRANSLATE_NOOP("Exception", "Error: Result is not a solid"));
    }
    TopoDS_Shape result = solidBuilder.Shape();

    BRepClass3d_SolidClassifier solidClassifier(result);
    solidClassifier.PerformInfinitePoint(Precision::Confusion());
    if (solidClassifier.State() == TopAbs_IN) {
        result.Reverse();
    }

    return result;
}


static gp_Ax1 getLateralFaceAxis(const TopoDS_Face& face)
{
    if (face.IsNull()) {
        throw Base::ValueError("LateralFace does not reference a valid shape/face.");
    }

    BRepAdaptor_Surface surface(face);

    switch (surface.GetType()) {
        case GeomAbs_Cylinder:
            return surface.Cylinder().Axis();
        case GeomAbs_Cone:
            return surface.Cone().Axis();
        default:
            throw Base::ValueError("The selected face must be cylindrical or conical.");
    }
}

TopoDS_Face ThreadUtils::getSelectedFace(const App::PropertyLinkSub& faceProp)
{
    App::DocumentObject* obj = faceProp.getValue();
    if (!obj || !obj->getNameInDocument()) {
        return TopoDS_Face();
    }

    const std::vector<std::string>& subs = faceProp.getSubValues();
    if (subs.size() != 1 || subs.front().empty()) {
        return TopoDS_Face();
    }

    auto feature = dynamic_cast<Part::Feature*>(obj);
    if (!feature) {
        return TopoDS_Face();
    }

    const Part::TopoShape& topoShape = feature->Shape.getShape();

    if (topoShape.isNull()) {
        return TopoDS_Face();
    }

    TopoDS_Shape subShape;
    try {
        subShape = topoShape.getSubShape(subs.front().c_str());
    }
    catch (const Standard_Failure& e) {
        Base::Console().warning("getSelectedFace: OCCT exception: %s\n", e.GetMessageString());
        return TopoDS_Face();
    }
    catch (const Base::Exception& e) {
        Base::Console().warning("getSelectedFace: %s\n", e.what());
        return TopoDS_Face();
    }

    if (subShape.IsNull() || subShape.ShapeType() != TopAbs_FACE) {
        return TopoDS_Face();
    }

    return TopoDS::Face(subShape);
}

double ThreadUtils::getConicalAngle(const App::PropertyLinkSub& lateralFace)
{
    const TopoDS_Face face = getSelectedFace(lateralFace);
    if (getFaceType(face) == FaceType::Cone) {
        return BRepAdaptor_Surface(face).Cone().SemiAngle();
    }

    return 0.0;
}

double ThreadUtils::getCylinderDiameter(const TopoDS_Face& face)
{
    if (face.IsNull()) {
        return -1.0;
    }
    BRepAdaptor_Surface surface(face);
    return surface.GetType() == GeomAbs_Cylinder ? 2.0 * surface.Cylinder().Radius() : -1.0;
}

static double getLateralFaceDiameterAtPoint(const TopoDS_Face& face, const gp_Pnt& point)
{
    const gp_Ax1 axis = getLateralFaceAxis(face);
    BRepAdaptor_Surface surface(face);
    if (surface.GetType() == GeomAbs_Cylinder) {
        return 2.0 * surface.Cylinder().Radius();
    }

    const gp_Cone cone = surface.Cone();
    const double axialDistance = gp_Vec(axis.Location(), point).Dot(gp_Vec(axis.Direction()));
    const double radius = cone.RefRadius() + axialDistance * std::tan(cone.SemiAngle());
    if (!std::isfinite(radius) || radius <= Precision::Confusion()) {
        throw Base::ValueError("Thread error: Invalid cone radius at the thread start.");
    }
    return 2.0 * radius;
}

double ThreadUtils::getLateralFaceDiameter(const App::PropertyLinkSub& lateralFace)
{
    const TopoDS_Face face = getSelectedFace(lateralFace);
    return getLateralFaceDiameterAtPoint(
        face,
        getThreadStartPoint(lateralFace, getLateralFaceAxis(face).Direction())
    );
}

double ThreadUtils::getLateralFaceDiameter(
    const App::PropertyLinkSub& lateralFace,
    const App::PropertyLinkSub& startPlane
)
{
    return getLateralFaceDiameterAtPoint(
        getSelectedFace(lateralFace),
        getThreadStartPoint(lateralFace, startPlane)
    );
}

bool ThreadUtils::isConicalFace(const App::PropertyLinkSub& lateralFace) const
{
    return getFaceType(getSelectedFace(lateralFace)) == FaceType::Cone;
}

bool ThreadUtils::isInternalFace(const App::PropertyLinkSub& faceProp, const TopoDS_Shape& solid)
{
    if (solid.IsNull()) {
        return false;
    }

    const TopoDS_Face face = getSelectedFace(faceProp);

    if (face.IsNull()) {
        return false;
    }

    BRepAdaptor_Surface surface(face);

    const GeomAbs_SurfaceType surfaceType = surface.GetType();


    if (surfaceType != GeomAbs_Cylinder && surfaceType != GeomAbs_Cone) {

        return false;
    }


    gp_Ax1 axis;

    if (surfaceType == GeomAbs_Cylinder) {

        const gp_Cylinder cylinder = surface.Cylinder();

        axis = cylinder.Axis();
    }
    else if (surfaceType == GeomAbs_Cone) {

        const gp_Cone cone = surface.Cone();

        axis = cone.Axis();
    }


    Standard_Real u1, u2, v1, v2;

    BRepTools::UVBounds(face, u1, u2, v1, v2);

    const Standard_Real u = (u1 + u2) * 0.5;

    const Standard_Real v = (v1 + v2) * 0.5;

    gp_Pnt point;
    gp_Vec du;
    gp_Vec dv;

    surface.D1(u, v, point, du, dv);


    gp_Vec normal = du.Crossed(dv);

    if (normal.Magnitude() < Precision::Confusion()) {

        return false;
    }

    normal.Normalize();

    if (face.Orientation() == TopAbs_REVERSED) {

        normal.Reverse();
    }


    gp_Vec axisDirection = axis.Direction();

    axisDirection.Normalize();

    const gp_Vec axisToPoint(axis.Location(), point);

    const Standard_Real axialDistance = axisToPoint.Dot(axisDirection);

    const gp_Pnt axisPoint = axis.Location().Translated(axisDirection * axialDistance);

    gp_Vec radial(axisPoint, point);

    if (radial.Magnitude() < Precision::Confusion()) {

        return false;
    }

    radial.Normalize();


    const double dot = normal.Dot(radial);

    constexpr double tolerance = 1e-9;

    if (dot < -tolerance) {
        return true;
    }

    if (dot > tolerance) {
        return false;
    }

    return false;
}

App::DocumentObjectExecReturn* ThreadUtils::validateParameters(const App::PropertyLinkSub& lateralFace)
{
    const TopoDS_Face threadedFace = getSelectedFace(lateralFace);

    if (threadedFace.IsNull()) {
        return new App::DocumentObjectExecReturn(
            QT_TRANSLATE_NOOP("Exception", "Please select a cylindrical or conical face.")
        );
    }

    if (getFaceType(threadedFace) == FaceType::Invalid) {
        return new App::DocumentObjectExecReturn(
            QT_TRANSLATE_NOOP("Exception", "The selected face must be cylindrical or conical")
        );
    }

    return App::DocumentObject::StdReturn;
}

gp_Vec ThreadUtils::computePerpendicular(const gp_Vec& zDir) const
{
    gp_Vec xDir;

    if (std::abs(zDir.Z() - zDir.X()) > Precision::Confusion()) {
        xDir = gp_Vec(zDir.Z(), 0, -zDir.X());
    }
    else if (std::abs(zDir.Z() - zDir.Y()) > Precision::Confusion()) {
        xDir = gp_Vec(zDir.Y(), -zDir.X(), 0);
    }
    else {
        xDir = gp_Vec(0, -zDir.Z(), zDir.Y());
    }

    xDir.Normalize();
    return xDir;
}

gp_Pnt ThreadUtils::getThreadAxisOrigin(const App::PropertyLinkSub& lateralFace)
{
    return getLateralFaceAxis(getSelectedFace(lateralFace)).Location();
}

gp_Vec ThreadUtils::getThreadZAxis(const App::PropertyLinkSub& lateralFace) const
{
    if (lateralFace.getValue() == nullptr) {
        throw Base::ValueError("LateralFace property is null or not assigned.");
    }

    return gp_Vec(getLateralFaceAxis(getSelectedFace(lateralFace)).Direction());
}

double ThreadUtils::getThroughAllLength(TopoShape base) const
{
    Bnd_Box box;

    if (!base.isNull()) {
        BRepBndLib::Add(base.getShape(), box);
    }

    box.SetGap(0.0);

    return 2.02 * sqrt(box.SquareExtent());
}

gp_Pnt ThreadUtils::getThreadStartPoint(const App::PropertyLinkSub& lateralFace, const gp_Dir& zDir) const
{
    const TopoDS_Face face = getSelectedFace(lateralFace);

    if (face.IsNull()) {
        throw Base::RuntimeError("Thread error: selected face is null");
    }

    const gp_Pnt axisOrigin = getLateralFaceAxis(face).Location();

    TopTools_IndexedMapOfShape vertices;
    TopExp::MapShapes(face, TopAbs_VERTEX, vertices);

    if (vertices.IsEmpty()) {
        throw Base::RuntimeError("Thread error: selected face has no vertices");
    }

    double minProjection = std::numeric_limits<double>::max();
    bool found = false;

    for (int i = 1; i <= vertices.Extent(); ++i) {
        const TopoDS_Vertex vertex = TopoDS::Vertex(vertices(i));
        const gp_Pnt point = BRep_Tool::Pnt(vertex);

        const gp_Vec toPoint(axisOrigin, point);
        const double projection = toPoint.Dot(gp_Vec(zDir));

        if (projection < minProjection) {
            minProjection = projection;
            found = true;
        }
    }

    if (!found) {
        throw Base::RuntimeError("Thread error: could not determine thread start point");
    }

    const gp_Pnt startPoint = axisOrigin.Translated(minProjection * gp_Vec(zDir));

    return startPoint;
}


Part::TopoShape ThreadUtils::reduceExternalThreadBase(
    Part::TopoShape base,
    const App::PropertyLinkSub& lateralFace,
    double majorDiameter,
    double minorDiameter,
    double length,
    const gp_Pnt& startPoint
)
{
    if (!std::isfinite(majorDiameter) || !std::isfinite(minorDiameter) || !std::isfinite(length)
        || length <= Precision::Confusion() || majorDiameter <= Precision::Confusion()
        || minorDiameter <= Precision::Confusion() || minorDiameter >= majorDiameter) {
        throw Base::ValueError(
            QT_TRANSLATE_NOOP("Exception", "Invalid major or minor thread diameter")
        );
    }

    gp_Vec zDir = getThreadZAxis(lateralFace);
    zDir.Normalize();

    const gp_Ax2 axis(startPoint, gp_Dir(zDir));

    const double majorRadius = majorDiameter / 2.0;
    const double minorRadius = minorDiameter / 2.0;

    const bool conicalSupport = isConicalFace(lateralFace);
    const double outerSlope = conicalSupport ? std::tan(getConicalAngle(lateralFace)) : 0.0;
    const double innerSlope = outerSlope;
    const double outerEndRadius = majorRadius + length * outerSlope;
    const double innerEndRadius = minorRadius + length * innerSlope;
    validateThreadRadii(majorRadius, outerEndRadius);
    validateThreadRadii(minorRadius, innerEndRadius);
    if (innerEndRadius >= outerEndRadius - Precision::Confusion()) {
        throw Base::ValueError(
            QT_TRANSLATE_NOOP("Exception", "Thread error: Reduced thread base exceeds the support radius")
        );
    }

    const auto makeVolume = [&](double firstRadius, double lastRadius) -> TopoDS_Shape {
        if (std::abs(lastRadius - firstRadius) <= Precision::Confusion()) {
            return BRepPrimAPI_MakeCylinder(axis, firstRadius, length).Shape();
        }
        return BRepPrimAPI_MakeCone(axis, firstRadius, lastRadius, length).Shape();
    };
    const TopoDS_Shape outer = makeVolume(majorRadius, outerEndRadius);
    const TopoDS_Shape inner = makeVolume(minorRadius, innerEndRadius);

    BRepAlgoAPI_Cut ring(outer, inner);
    ring.Build();

    if (!ring.IsDone() || ring.Shape().IsNull()) {
        throw Base::RuntimeError("Thread error: failed to create thread reduction volume");
    }

    Part::TopoShape result;
    result.makeElementBoolean(Part::OpCodes::Cut, {base, Part::TopoShape(ring.Shape())}, nullptr, 0.0);

    if (result.isNull()) {
        throw Base::RuntimeError("Thread error: failed to reduce external thread base");
    }

    return result;
}


gp_Dir ThreadUtils::getThreadAxisDir(const App::PropertyLinkSub& lateralFace)
{
    return getLateralFaceAxis(getSelectedFace(lateralFace)).Direction();
}


TopoDS_Shape ThreadUtils::getSelectedSubShape(const App::PropertyLinkSub& prop)
{
    App::DocumentObject* obj = prop.getValue();
    if (!obj) {
        return TopoDS_Shape();
    }

    const std::vector<std::string>& subs = prop.getSubValues();

    if (obj->getTypeId().isDerivedFrom(Base::Type::fromName("Part::DatumPoint"))
        || obj->getTypeId().isDerivedFrom(Base::Type::fromName("Part::DatumLine"))
        || obj->getTypeId().isDerivedFrom(Base::Type::fromName("Part::DatumPlane"))
        || obj->getTypeId().isDerivedFrom(Base::Type::fromName("PartDesign::Datum"))
        || obj->getTypeId().isDerivedFrom(Base::Type::fromName("PartDesign::Point"))
        || obj->getTypeId().isDerivedFrom(Base::Type::fromName("PartDesign::Line"))
        || obj->getTypeId().isDerivedFrom(Base::Type::fromName("PartDesign::Plane"))) {

        const App::Property* rawPlacement = obj->getPropertyByName("Placement");
        if (!rawPlacement
            || !rawPlacement->getTypeId().isDerivedFrom(App::PropertyPlacement::getClassTypeId())) {
            return TopoDS_Shape();
        }

        const auto* propPlacement = static_cast<const App::PropertyPlacement*>(rawPlacement);
        const Base::Placement trsf = propPlacement->getValue();
        const Base::Vector3d pos = trsf.getPosition();

        if (obj->getTypeId().isDerivedFrom(Base::Type::fromName("Part::DatumPoint"))
            || obj->getTypeId().isDerivedFrom(Base::Type::fromName("PartDesign::Point"))) {
            BRepBuilderAPI_MakeVertex mkVertex(gp_Pnt(pos.x, pos.y, pos.z));
            return mkVertex.Vertex();
        }

        if (obj->getTypeId().isDerivedFrom(Base::Type::fromName("Part::DatumLine"))
            || obj->getTypeId().isDerivedFrom(Base::Type::fromName("PartDesign::Line"))) {
            const Base::Rotation rot = trsf.getRotation();
            Base::Vector3d dir(0, 0, 1);
            rot.multVec(dir, dir);

            const gp_Pnt pnt(pos.x, pos.y, pos.z);
            const gp_Dir direction(dir.x, dir.y, dir.z);
            const gp_Lin line(pnt, direction);

            BRepBuilderAPI_MakeEdge mkEdge(line, -1000.0, 1000.0);
            return mkEdge.Edge();
        }

        if (obj->getTypeId().isDerivedFrom(Base::Type::fromName("Part::DatumPlane"))
            || obj->getTypeId().isDerivedFrom(Base::Type::fromName("PartDesign::Plane"))) {
            const Base::Rotation rot = trsf.getRotation();
            Base::Vector3d normal(0, 0, 1);
            rot.multVec(normal, normal);

            const gp_Pnt pnt(pos.x, pos.y, pos.z);
            const gp_Dir dirNormal(normal.x, normal.y, normal.z);
            const gp_Pln plane(pnt, dirNormal);

            BRepBuilderAPI_MakeFace mkFace(plane, -1000.0, 1000.0, -1000.0, 1000.0);
            return mkFace.Face();
        }
    }

    auto* feature = dynamic_cast<Part::Feature*>(obj);
    if (!feature) {
        return TopoDS_Shape();
    }

    const Part::TopoShape& topoShape = feature->Shape.getShape();
    if (topoShape.isNull()) {
        return TopoDS_Shape();
    }

    if (subs.empty() || subs.front().empty()) {
        return topoShape.getShape();
    }

    TopoDS_Shape subShape;
    try {
        subShape = topoShape.getSubShape(subs.front().c_str());
    }
    catch (const Standard_Failure& e) {
        Base::Console().warning("getSelectedSubShape: OCCT exception: %s\n", e.GetMessageString());
        return TopoDS_Shape();
    }
    catch (const Base::Exception& e) {
        Base::Console().warning("getSelectedSubShape: %s\n", e.what());
        return TopoDS_Shape();
    }

    if (subShape.IsNull()) {
        return TopoDS_Shape();
    }

    return subShape;
}


std::vector<gp_Pnt> ThreadUtils::findLineCurveIntersections(
    const gp_Lin& line,
    const BRepAdaptor_Curve& curve
)
{
    std::vector<gp_Pnt> intersections;

    Handle(Geom_Curve) geomCurve = curve.Curve().Curve();

    if (geomCurve.IsNull()) {
        return intersections;
    }

    Handle(Geom_Line) geomLine = new Geom_Line(line);

    GeomAPI_ExtremaCurveCurve extrema(geomLine, geomCurve);

    const Standard_Integer nbExtrema = extrema.NbExtrema();
    const double tolerance = Precision::Confusion() * 10.0;

    for (Standard_Integer i = 1; i <= nbExtrema; ++i) {

        gp_Pnt linePoint;
        gp_Pnt curvePoint;

        extrema.Points(i, linePoint, curvePoint);

        const double distance = linePoint.Distance(curvePoint);

        if (distance <= tolerance) {
            bool alreadyExists = false;

            for (const gp_Pnt& existing : intersections) {
                if (existing.Distance(curvePoint) <= tolerance) {
                    alreadyExists = true;
                    break;
                }
            }

            if (!alreadyExists) {
                intersections.push_back(curvePoint);
            }
        }
    }

    return intersections;
}

gp_Pnt ThreadUtils::getPlaneLineIntersection(const gp_Pln& plane, const gp_Lin& line)
{
    const gp_Pnt& lineOrigin = line.Location();
    const gp_Dir& lineDir = line.Direction();

    const gp_Pnt& planeOrigin = plane.Location();
    const gp_Dir& planeNormal = plane.Axis().Direction();

    const double dx = planeOrigin.X() - lineOrigin.X();
    const double dy = planeOrigin.Y() - lineOrigin.Y();
    const double dz = planeOrigin.Z() - lineOrigin.Z();

    const double denominator = planeNormal.X() * lineDir.X() + planeNormal.Y() * lineDir.Y()
        + planeNormal.Z() * lineDir.Z();

    if (Abs(denominator) <= Precision::Angular()) {
        throw Base::ValueError(
            QT_TRANSLATE_NOOP("Exception", "Thread axis is parallel to the selected plane.")
        );
    }

    const double numerator = planeNormal.X() * dx + planeNormal.Y() * dy + planeNormal.Z() * dz;

    const double t = numerator / denominator;

    const gp_Pnt intersection = lineOrigin.Translated(gp_Vec(lineDir) * t);

    const double distanceToPlane = plane.Distance(intersection);

    return intersection;
}

gp_Pnt ThreadUtils::getThreadStartPoint(
    const App::PropertyLinkSub& lateralFace,
    const App::PropertyLinkSub& startPlane
)
{
    gp_Vec zDir = getThreadZAxis(lateralFace);
    zDir.Normalize();
    const gp_Pnt axisOrigin = getThreadStartPoint(lateralFace, gp_Dir(zDir));

    const gp_Dir axisDir = getThreadAxisDir(lateralFace);
    const gp_Ax1 threadAxis(axisOrigin, axisDir);
    const gp_Lin axisLine(threadAxis);

    auto* obj = startPlane.getValue();
    if (obj == nullptr) {
        return axisOrigin;
    }

    const TopoDS_Shape& shape = getSelectedSubShape(startPlane);

    if (shape.IsNull()) {
        return axisOrigin;
    }

    switch (shape.ShapeType()) {
        case TopAbs_VERTEX: {
            const gp_Pnt pt = BRep_Tool::Pnt(TopoDS::Vertex(shape));
            if (axisLine.Distance(pt) > Precision::Confusion() * 10) {
                throw Base::ValueError(
                    QT_TRANSLATE_NOOP("Exception", "Selected point does not lie on the thread axis.")
                );
            }
            return pt;
        }

        case TopAbs_EDGE: {
            BRepAdaptor_Curve curveAdaptor(TopoDS::Edge(shape));

            const std::vector<gp_Pnt> intersections
                = findLineCurveIntersections(axisLine, curveAdaptor);

            if (intersections.empty()) {
                throw Base::ValueError("Selected edge does not intersect the thread axis.");
            }

            return intersections.front();
        }

        case TopAbs_FACE: {
            const TopoDS_Face face = TopoDS::Face(shape);
            BRepAdaptor_Surface surfAdaptor(face);

            if (surfAdaptor.GetType() == GeomAbs_Plane) {
                const gp_Pln plane = surfAdaptor.Plane();

                const gp_Pnt intersection = getPlaneLineIntersection(plane, axisLine);

                return intersection;
            }

            IntCurvesFace_ShapeIntersector intersector;
            intersector.Load(face, Precision::Confusion());
            intersector.Perform(axisLine, -1e5, 1e5);

            if (!intersector.IsDone() || intersector.NbPnt() == 0) {
                throw Base::ValueError("Selected face/surface does not intersect the thread axis.");
            }

            gp_Pnt bestPoint;
            double minDistance = std::numeric_limits<double>::max();

            for (int i = 1; i <= intersector.NbPnt(); ++i) {
                const gp_Pnt pnt = intersector.Pnt(i);
                const double dist = pnt.Distance(axisOrigin);

                if (dist < minDistance) {
                    minDistance = dist;
                    bestPoint = pnt;
                }
            }

            return bestPoint;
        }
    }

    throw Base::ValueError("Invalid start object selected for thread calculation.");
}

gp_Pnt ThreadUtils::getThreadFarPoint(const App::PropertyLinkSub& lateralFace, const gp_Dir& zDir) const
{
    const TopoDS_Face face = getSelectedFace(lateralFace);

    if (face.IsNull()) {
        throw Base::RuntimeError("Thread error: selected face is null");
    }

    const gp_Pnt axisOrigin = getLateralFaceAxis(face).Location();

    TopTools_IndexedMapOfShape vertices;
    TopExp::MapShapes(face, TopAbs_VERTEX, vertices);

    if (vertices.IsEmpty()) {
        throw Base::RuntimeError("Thread error: selected face has no vertices");
    }

    double maxProjection = std::numeric_limits<double>::lowest();
    bool found = false;

    for (int i = 1; i <= vertices.Extent(); ++i) {
        const TopoDS_Vertex vertex = TopoDS::Vertex(vertices(i));
        const gp_Pnt point = BRep_Tool::Pnt(vertex);

        const gp_Vec toPoint(axisOrigin, point);
        const double projection = toPoint.Dot(gp_Vec(zDir));

        if (projection > maxProjection) {
            maxProjection = projection;
            found = true;
        }
    }

    if (!found) {
        throw Base::RuntimeError("Thread error: could not determine thread end point");
    }

    const gp_Pnt endPoint = axisOrigin.Translated(maxProjection * gp_Vec(zDir));

    return endPoint;
}

gp_Pnt ThreadUtils::getThreadEndPoint(
    const App::PropertyLinkSub& lateralFace,
    const App::PropertyLinkSub& upToGeometry,
    const gp_Pnt& startPoint
)
{
    gp_Vec zDir = getThreadZAxis(lateralFace);
    zDir.Normalize();

    const gp_Dir axisDir = getThreadAxisDir(lateralFace);
    const gp_Ax1 threadAxis(startPoint, axisDir);
    const gp_Lin axisLine(threadAxis);

    auto* obj = upToGeometry.getValue();
    if (obj == nullptr) {
        return getThreadFarPoint(lateralFace, gp_Dir(zDir));
    }

    const TopoDS_Shape& shape = getSelectedSubShape(upToGeometry);

    if (shape.IsNull()) {
        return getThreadFarPoint(lateralFace, gp_Dir(zDir));
    }

    switch (shape.ShapeType()) {
        case TopAbs_VERTEX: {
            const gp_Pnt pt = BRep_Tool::Pnt(TopoDS::Vertex(shape));
            if (axisLine.Distance(pt) > Precision::Confusion() * 10) {
                throw Base::ValueError(
                    QT_TRANSLATE_NOOP("Exception", "Selected point does not lie on the thread axis.")
                );
            }
            return pt;
        }

        case TopAbs_EDGE: {
            BRepAdaptor_Curve curveAdaptor(TopoDS::Edge(shape));

            const std::vector<gp_Pnt> intersections
                = findLineCurveIntersections(axisLine, curveAdaptor);

            if (intersections.empty()) {
                throw Base::ValueError("Selected edge does not intersect the thread axis.");
            }

            gp_Pnt bestPoint;
            double minDistance = std::numeric_limits<double>::max();
            bool found = false;
            for (const gp_Pnt& pnt : intersections) {
                const double dist = gp_Vec(startPoint, pnt).Dot(gp_Vec(axisDir));
                if (dist > Precision::Confusion() && dist < minDistance) {
                    minDistance = dist;
                    bestPoint = pnt;
                    found = true;
                }
            }
            if (!found) {
                throw Base::ValueError(
                    "Selected end edge does not intersect the thread axis ahead of the start."
                );
            }
            return bestPoint;
        }

        case TopAbs_FACE: {
            const TopoDS_Face face = TopoDS::Face(shape);
            BRepAdaptor_Surface surfAdaptor(face);

            if (surfAdaptor.GetType() == GeomAbs_Plane) {
                const gp_Pln plane = surfAdaptor.Plane();
                const gp_Pnt intersection = getPlaneLineIntersection(plane, axisLine);
                return intersection;
            }

            IntCurvesFace_ShapeIntersector intersector;
            intersector.Load(face, Precision::Confusion());
            intersector.Perform(axisLine, -1e5, 1e5);

            if (!intersector.IsDone() || intersector.NbPnt() == 0) {
                throw Base::ValueError("Selected face/surface does not intersect the thread axis.");
            }

            gp_Pnt bestPoint;
            double minDistance = std::numeric_limits<double>::max();

            for (int i = 1; i <= intersector.NbPnt(); ++i) {
                const gp_Pnt pnt = intersector.Pnt(i);
                const double dist = gp_Vec(startPoint, pnt).Dot(gp_Vec(axisDir));

                if (dist > Precision::Confusion() && dist < minDistance) {
                    minDistance = dist;
                    bestPoint = pnt;
                }
            }
            if (minDistance == std::numeric_limits<double>::max()) {
                throw Base::ValueError(
                    "Selected end surface does not intersect the thread axis ahead of the start."
                );
            }

            return bestPoint;
        }
    }

    throw Base::ValueError("Invalid end object selected for thread calculation.");
}

double ThreadUtils::getUpToGeometryLength(
    const App::PropertyLinkSub& upToGeometry,
    const App::PropertyLinkSub& lateralFace,
    const App::PropertyLinkSub& startPlane
)
{
    const gp_Pnt startPoint = getThreadStartPoint(lateralFace, startPlane);
    const gp_Pnt endPoint = getThreadEndPoint(lateralFace, upToGeometry, startPoint);

    return gp_Vec(startPoint, endPoint).Dot(getThreadZAxis(lateralFace).Normalized());
}

double ThreadUtils::getUpToFirstLength(
    const App::PropertyLinkSub& lateralFace,
    const App::PropertyLinkSub& startFace,
    Part::TopoShape base,
    const int threadType,
    const int threadSize,
    const int threadPitch,
    const bool isInternalThread,
    const bool useCustomThreadClearance,
    const double customThreadClearance,
    App::PropertyEnumeration& threadClass,
    const std::string& series,
    const CustomThreadValues& custom
)
{
    const ThreadManager::ResolvedThreadSelection selection
        = manager->resolveThreadSelection(threadType, threadSize, threadPitch, series, custom);
    const double majorRadius = selection.majorDiameter / 2.0;

    double clearance;
    if (useCustomThreadClearance) {
        clearance = customThreadClearance / 2.0;
    }
    else {
        clearance = manager->getThreadClassClearance(selection.pitch, threadClass) / 2.0;
    }

    const double correctedMajorRadius = isInternalThread ? (majorRadius + clearance)
                                                         : (majorRadius - clearance);

    gp_Vec zDirVec = getThreadZAxis(lateralFace);
    zDirVec.Normalize();
    const gp_Dir zDir(zDirVec);

    const gp_Pnt startPoint = getThreadStartPoint(lateralFace, startFace);

    double guideLength = base.isNull() ? 1.0e6 : getThroughAllLength(base);
    if (guideLength <= Precision::Confusion()) {
        guideLength = 1.0e6;
    }

    const gp_Ax2 axis(startPoint, zDir);

    validateThreadRadii(correctedMajorRadius, correctedMajorRadius);
    const double radialSlope = isConicalFace(lateralFace) ? std::tan(getConicalAngle(lateralFace)) : 0.0;
    if (radialSlope < 0.0) {
        guideLength = std::min(guideLength, correctedMajorRadius / -radialSlope);
    }

    TopoDS_Shape guideShape;
    if (std::abs(guideLength * radialSlope) > Precision::Confusion()) {
        const double endRadius = std::max(0.0, correctedMajorRadius + guideLength * radialSlope);
        BRepPrimAPI_MakeCone mkCone(axis, correctedMajorRadius, endRadius, guideLength);
        guideShape = mkCone.Shape();
    }
    else {
        BRepPrimAPI_MakeCylinder mkCyl(axis, correctedMajorRadius, guideLength);
        guideShape = mkCyl.Shape();
    }

    if (guideShape.IsNull()) {
        Base::Console().error("getUpToFirstLength: guideShape is null!\n");
        throw Base::RuntimeError("Thread error: failed to build guide shape for UpToFirst calculation");
    }

    if (base.isNull() || base.getShape().IsNull()) {
        return guideLength;
    }

    BRepAlgoAPI_Common common(guideShape, base.getShape());
    common.Build();

    if (!common.IsDone() || common.Shape().IsNull()) {
        return guideLength;
    }

    const TopoDS_Shape overlap = common.Shape();

    TopTools_IndexedMapOfShape vertices;
    TopExp::MapShapes(overlap, TopAbs_VERTEX, vertices);

    if (vertices.IsEmpty()) {
        return guideLength;
    }

    double minProjection = std::numeric_limits<double>::max();
    bool found = false;

    for (int i = 1; i <= vertices.Extent(); ++i) {
        const gp_Pnt point = BRep_Tool::Pnt(TopoDS::Vertex(vertices(i)));
        const gp_Vec toPoint(startPoint, point);
        const double projection = toPoint.Dot(gp_Vec(zDir));

        if (projection > Precision::Confusion() && projection < minProjection) {
            minProjection = projection;
            found = true;
        }
    }

    if (!found) {
        return guideLength;
    }

    return minProjection;
}

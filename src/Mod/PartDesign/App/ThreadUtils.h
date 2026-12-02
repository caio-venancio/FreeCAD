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

#include "ThreadManager.h"

namespace PartDesign
{


class PartDesignExport ThreadUtils
{
public:
    explicit ThreadUtils(const ThreadManager* threadManager)
        : manager {threadManager}
    {}

    TopoDS_Shape makeThread(
        const gp_Vec& xDir,
        const gp_Vec& zDir,
        double length,
        const int threadType,
        const int threadSize,
        const int threadPitch,
        const int leftHanded,
        App::PropertyEnumeration& threadClass,
        const bool isInternalThread,
        const double taperSlope,
        const bool useCustomThreadClearance,
        const double customThreadClearance,
        const double farEndTrim,
        const double usefulThreadLength = 0.0,
        const std::string& series = {},
        const CustomThreadValues& custom = {},
        const bool truncated = false
    );
    App::DocumentObjectExecReturn* validateParameters(const App::PropertyLinkSub& lateralFace);
    bool isInternalFace(const App::PropertyLinkSub& faceProp, const TopoDS_Shape& solid);
    gp_Vec getThreadZAxis(const App::PropertyLinkSub& lateralFace) const;
    gp_Pnt getThreadAxisOrigin(const App::PropertyLinkSub& lateralFace);
    gp_Vec computePerpendicular(const gp_Vec&) const;
    gp_Pnt getThreadStartPoint(
        const App::PropertyLinkSub& lateralFace,
        const App::PropertyLinkSub& startPlane
    );

    gp_Pnt getThreadStartPoint(const App::PropertyLinkSub& lateralFace, const gp_Dir& zDir) const;
    gp_Dir getThreadAxisDir(const App::PropertyLinkSub& lateralFace);
    /// Major/minor diameters are measured at startPoint; length follows the face axis.
    Part::TopoShape reduceExternalThreadBase(
        Part::TopoShape base,
        const App::PropertyLinkSub& lateralFace,
        double majorDiameter,
        double minorDiameter,
        double length,
        const gp_Pnt& startPoint
    );
    gp_Pnt getPlaneLineIntersection(const gp_Pln& plane, const gp_Lin& line);
    std::vector<gp_Pnt> findLineCurveIntersections(const gp_Lin& line, const BRepAdaptor_Curve& curve);
    struct NormalizedThreadSupport
    {
        double xAtYZero;
        double slope;
    };
    struct ThreadEndTrims
    {
        double nearEnd;
        double farEnd;
    };
    static ThreadEndTrims calculateThreadEndTrims(
        const TopoDS_Wire& normalizedProfile,
        double pitch,
        const NormalizedThreadSupport& nearSupport,
        const NormalizedThreadSupport& farSupport
    );
    ThreadEndTrims getThreadEndTrims(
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
        bool referenceAtStart = false,
        double supportTaperSlope = 0.0,
        const std::string& series = {},
        const CustomThreadValues& custom = {},
        bool truncated = false
    ) const;
    double getThroughAllLength(TopoShape base) const;
    double getUpToGeometryLength(
        const App::PropertyLinkSub& upToGeometry,
        const App::PropertyLinkSub& lateralFace,
        const App::PropertyLinkSub& startPlane
    );
    double getUpToFirstLength(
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
        const std::string& series = {},
        const CustomThreadValues& custom = {}
    );
    gp_Pnt getThreadEndPoint(
        const App::PropertyLinkSub& lateralFace,
        const App::PropertyLinkSub& upToGeometry,
        const gp_Pnt& startPoint
    );
    gp_Pnt getThreadFarPoint(const App::PropertyLinkSub& lateralFace, const gp_Dir& zDir) const;
    /// Signed semi-angle in radians relative to the lateral face axis; zero for cylinders.
    double getConicalAngle(const App::PropertyLinkSub& lateralFace);
    static const char* DepthTypeEnums[];
    static const char* ThreadDirectionEnums[];

    static const char* ThreadClass_None_Enums[];

    double getCylinderDiameter(const TopoDS_Face& face);
    double getLateralFaceDiameter(const App::PropertyLinkSub& lateralFace);
    double getLateralFaceDiameter(
        const App::PropertyLinkSub& lateralFace,
        const App::PropertyLinkSub& startPlane
    );
    bool isConicalFace(const App::PropertyLinkSub& lateralFace) const;
private:
    std::optional<Part::TopoShape> prepareThreadProfile(
        const ThreadManager::ResolvedThreadSelection& selection,
        bool isInternalThread,
        bool truncated,
        double majorRadius,
        const gp_Vec& xDir,
        const gp_Vec& zDir
    ) const;
    Part::TopoShape makeLegacyThreadProfile(
        const std::string& threadType,
        double majorRadius,
        double pitch,
        const gp_Vec& xDir,
        const gp_Vec& zDir
    ) const;
    Part::TopoShape makeExtendedWhitworthThreadProfile(
        double majorRadius,
        double pitch,
        const gp_Vec& xDir,
        const gp_Vec& zDir
    ) const;
    void rotateToNormal(const gp_Dir& helixAxis, const gp_Dir& normalAxis, TopoDS_Shape& helixShape) const;
    static TopoDS_Face getSelectedFace(const App::PropertyLinkSub& faceProp);
    static TopoDS_Shape getSelectedSubShape(const App::PropertyLinkSub& prop);

    const ThreadManager* manager;
};

}  // namespace PartDesign

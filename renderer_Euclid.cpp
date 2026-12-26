#include <GL/glew.h>
#include <GL/freeglut.h>

#include <stdio.h>
#include <vector>
#include <assert.h>
#include <math.h>
#include <memory.h>
#include <cstdio>
#include <cstdlib>
#include <algorithm>
#include <filesystem>

#include "renderer_Euclid.h"
#include "render_utils.h"
#include "ObjMtlImporter.h"
#include "PngImage.h"

using namespace std;
using namespace glm;

static void parseOBJFaceToken(
    const string& token,
    int& vertexIndex,
    int& normalIndex) {

    vertexIndex = 0;
    normalIndex = 0;

    // Supports:
    // f v
    // f v//n
    // f v/t/n
    // f v/t
    const size_t slash1 = token.find('/');

    if (slash1 == string::npos) {
        vertexIndex = atoi(token.c_str());
        return;
    }

    vertexIndex = atoi(token.substr(0, slash1).c_str());

    const size_t slash2 = token.find('/', slash1 + 1);

    if (slash2 == string::npos) {
        return;
    }

    if (slash2 + 1 < token.size()) {
        normalIndex = atoi(token.substr(slash2 + 1).c_str());
    }
}

static float wrapGuideAngleDeg(float angleDeg) {
    float wrapped = fmodf(angleDeg, 360.0f);

    if (wrapped > 180.0f) wrapped -= 360.0f;
    if (wrapped < -180.0f) wrapped += 360.0f;

    return wrapped;
}

static int getOffsetGridMajorEvery(float normalizedIncrement) {
    if (normalizedIncrement <= 0.0f) return 1;

    const float epsilon = 0.000001f;

    const bool baseTwelveFamily =
        fabsf(normalizedIncrement - 0.012f) < epsilon ||
        fabsf(normalizedIncrement - 0.12f) < epsilon;

    float normalizedMajorStep = 1.0f;

    if (baseTwelveFamily) {

        // 0.012 -> major every 0.12
        // 0.12  -> major every 1.20
        normalizedMajorStep = normalizedIncrement * 10.0f;
    }
    else if (normalizedIncrement < 0.1f) {

        // Decimal-hundredth family:
        //
        // 0.01, 0.02, 0.025, 0.05
        //
        // major lines occur every 0.10.
        normalizedMajorStep = 0.1f;
    }
    else {

        // Decimal-tenth family:
        //
        // 0.1, 0.2, 0.25, 0.5
        //
        // major lines occur every 1.0.
        normalizedMajorStep = 1.0f;
    }

    const int majorEvery =
        static_cast<int>(lroundf(normalizedMajorStep /
            normalizedIncrement));

    return std::max(1, majorEvery);
}

static vec3 rotationArcPoint(
    const EuclidRenderer::VolumeObjectBasis& bakedBasis,
    EuclidRenderer::VolumeAxisGuideMode guideMode,
    float angleRad,
    float radius) {

    const float c = cosf(angleRad);
    const float s = sinf(angleRad);

    switch (guideMode) {
    case EuclidRenderer::VOLUME_AXIS_GUIDE_PITCH:
        // YZ plane, beginning on +Y.
        return radius * (
            c * bakedBasis.yAxis +
            s * bakedBasis.zAxis
            );

    case EuclidRenderer::VOLUME_AXIS_GUIDE_YAW:
        // XZ plane, beginning on +X.
        return radius * (
            c * bakedBasis.xAxis -
            s * bakedBasis.zAxis
            );

    default:
    case EuclidRenderer::VOLUME_AXIS_GUIDE_ROLL:
        // XY plane, beginning on +X.
        return radius * (
            c * bakedBasis.xAxis +
            s * bakedBasis.yAxis
            );
    }
}

static void drawRotationDeltaGuide(
    const EuclidRenderer::VolumeObjectBasis& bakedBasis,
    EuclidRenderer::VolumeAxisGuideMode guideMode,
    float activeAngleDeg,
    float axisLen) {

    const float visualAngleDeg = wrapGuideAngleDeg(activeAngleDeg);
    const float visualAngleRad = radians(visualAngleDeg);
    const float radius = axisLen * 0.62f;

    const int segments = std::max(
        8,
        std::min(96, static_cast<int>(fabsf(visualAngleDeg) / 4.0f) + 8)
    );

    // Angular sweep on the selected rotation plane.
    glLineWidth(2.0f);
    glColor4f(1.0f, 0.78f, 0.12f, 0.95f);
    glBegin(GL_LINE_STRIP);

    for (int i = 0; i <= segments; ++i) {
        const float t = static_cast<float>(i) / static_cast<float>(segments);
        const vec3 p = rotationArcPoint(
            bakedBasis,
            guideMode,
            visualAngleRad * t,
            radius
        );

        glVertex3f(p.x, p.y, p.z);
    }

    glEnd();

    // Delta vector/chord from the original +vector to its rotated endpoint.
    const vec3 start = rotationArcPoint(bakedBasis, guideMode, 0.0f, radius);
    const vec3 end = rotationArcPoint(bakedBasis, guideMode, visualAngleRad, radius);

    glLineWidth(1.8f);
    glColor4f(1.0f, 0.92f, 0.48f, 0.85f);
    glBegin(GL_LINES);
    glVertex3f(start.x, start.y, start.z);
    glVertex3f(end.x, end.y, end.z);
    glEnd();
}

EuclidRenderer::EuclidRenderer() :
    m_bInitialized(false),
    m_rad(0),
    m_pos(0),
    m_radCapacity(0),
    m_numParticles(0),
    m_pointSize(1.0f),
    m_particleRadius(0.125f * 0.5f),
    m_fov(60.0f),
    m_window_w(0),
    m_window_h(0),
    m_program0(0),
    m_program1(0),
    m_meshProgram(0),
    m_meshColorLocation(-1),
    m_meshLightDirLocation(-1),
    m_meshAmbientLocation(-1),
    m_vbo(0),
    m_radVBO(0),
    m_colorVBO(0) {

    _initGL();
    _initialize();
}

EuclidRenderer::~EuclidRenderer() {
    m_pos = 0;

    delete[] m_rad;
    m_rad = nullptr;

    // Deletes the OBJ VBO and clears the associated CPU data.
    clearParticleMeshOBJ();

    if (m_program0) {
        glDeleteProgram(m_program0);
        m_program0 = 0;
    }

    if (m_program1) {
        glDeleteProgram(m_program1);
        m_program1 = 0;
    }

    if (m_meshProgram) {
        glDeleteProgram(m_meshProgram);
        m_meshProgram = 0;
    }

    if (m_particlePosVBO) {
        glDeleteBuffers(
            1,
            &m_particlePosVBO
        );

        m_particlePosVBO = 0;
    }

    if (m_particleRadVBO) {
        glDeleteBuffers(
            1,
            &m_particleRadVBO
        );

        m_particleRadVBO = 0;
    }

    if (m_particleColorVBO) {
        glDeleteBuffers(
            1,
            &m_particleColorVBO
        );

        m_particleColorVBO = 0;
    }
}

void EuclidRenderer::setGridStyle(int majorEvery, bool drawMinor) {
    m_workspaceGrid.majorEvery = std::max(1, majorEvery);
    m_drawMinorGrid = drawMinor;
}

void EuclidRenderer::setWorkspaceGridVisibility(
    bool drawBoundary,
    bool drawMajor,
    bool drawMinor,
    bool drawAxes) {

    m_drawBoundaryGrid = drawBoundary;
    m_drawMajorGrid = drawMajor;
    m_drawMinorGrid = drawMinor;
    m_drawAxes = drawAxes;
}

void EuclidRenderer::setGridMode3D() {
    m_gridMode = GRID_3D;
}

void EuclidRenderer::setGridMode2D(GridPlane plane, int sliceOffset) {
    m_gridMode = GRID_2D;
    m_workPlane = plane;
    m_sliceOffset = sliceOffset;
}

void EuclidRenderer::drawAxes() {
    const float axisLen = 0.35f;

    glLineWidth(2.0f);
    glBegin(GL_LINES);

    glColor4f(1, 0, 0, 1);
    glVertex3f(0, 0, 0);
    glVertex3f(axisLen, 0, 0);

    glColor4f(0, 1, 0, 1);
    glVertex3f(0, 0, 0);
    glVertex3f(0, axisLen, 0);

    glColor4f(0, 0, 1, 1);
    glVertex3f(0, 0, 0);
    glVertex3f(0, 0, axisLen);

    glEnd();
    glLineWidth(1.0f);
}

void EuclidRenderer::drawWorkspaceBoundary() {
    const float s = -m_workspaceGrid.origin();

    glUseProgram(0);
    glDisable(GL_TEXTURE_2D);

    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);

    // Outer bounding cube.
    glLineWidth(1.5f);
    glColor4f(1.0f, 1.0f, 1.0f, 0.55f);

    glBegin(GL_LINES);

    // bottom square
    glVertex3f(-s, -s, -s); glVertex3f(s, -s, -s);
    glVertex3f(s, -s, -s); glVertex3f(s, -s, s);
    glVertex3f(s, -s, s); glVertex3f(-s, -s, s);
    glVertex3f(-s, -s, s); glVertex3f(-s, -s, -s);

    // top square
    glVertex3f(-s, s, -s); glVertex3f(s, s, -s);
    glVertex3f(s, s, -s); glVertex3f(s, s, s);
    glVertex3f(s, s, s); glVertex3f(-s, s, s);
    glVertex3f(-s, s, s); glVertex3f(-s, s, -s);

    // verticals
    glVertex3f(-s, -s, -s); glVertex3f(-s, s, -s);
    glVertex3f(s, -s, -s); glVertex3f(s, s, -s);
    glVertex3f(s, -s, s); glVertex3f(s, s, s);
    glVertex3f(-s, -s, s); glVertex3f(-s, s, s);

    glEnd();

    glLineWidth(1.0f);
    glDisable(GL_BLEND);
}

void EuclidRenderer::drawWorkspaceMajorGrid() {
    const float s = -m_workspaceGrid.origin();

    glUseProgram(0);
    glDisable(GL_TEXTURE_2D);

    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);

    // Sparse internal major grid, similar to EucliGen_ver002.
    glLineWidth(1.0f);
    glColor4f(1.0f, 1.0f, 1.0f, 0.12f);

    glBegin(GL_LINES);

    // The model preview shows every other major line, as in the original 4-unit view.
    const int stride = 2 * m_workspaceGrid.majorEvery;
    for (int i = 0; i <= m_workspaceGrid.dimension; i += stride) {
        const float v = -s + i * m_workspaceGrid.cellSize();

        // XY plane lines at z = 0
        glVertex3f(-s, v, 0.0f); glVertex3f(s, v, 0.0f);
        glVertex3f(v, -s, 0.0f); glVertex3f(v, s, 0.0f);

        // XZ plane lines at y = 0
        glVertex3f(-s, 0.0f, v); glVertex3f(s, 0.0f, v);
        glVertex3f(v, 0.0f, -s); glVertex3f(v, 0.0f, s);

        // YZ plane lines at x = 0
        glVertex3f(0.0f, -s, v); glVertex3f(0.0f, s, v);
        glVertex3f(0.0f, v, -s); glVertex3f(0.0f, v, s);
    }

    glEnd();

    glLineWidth(1.0f);
    glDisable(GL_BLEND);
}

void EuclidRenderer::drawVolumeAxes(
    VolumeAxisGuideMode guideMode,
    const VolumeObjectBasis& bakedBasis,
    const VolumeObjectBasis& effectiveBasis,
    float pitchDeg,
    float yawDeg,
    float rollDeg) {

    const float axisLen = 1.20f;

    const bool scaleGuide =
        guideMode == VOLUME_AXIS_GUIDE_X ||
        guideMode == VOLUME_AXIS_GUIDE_Y ||
        guideMode == VOLUME_AXIS_GUIDE_Z;

    const bool rotationGuide =
        guideMode == VOLUME_AXIS_GUIDE_PITCH ||
        guideMode == VOLUME_AXIS_GUIDE_YAW ||
        guideMode == VOLUME_AXIS_GUIDE_ROLL;
    // Scale editing dims the world-reference axes more strongly.
    // Rotation guides remain overlaid on visible world axes.

    const float defaultAlpha =
        scaleGuide
        ? 0.38f
        : (rotationGuide ? 0.82f : 0.95f);

    auto emitVector = [](
        const vec3& vector) {

            glVertex3f(0.0f, 0.0f, 0.0f);
            glVertex3f(vector.x, vector.y, vector.z);
    };

    // -----------------------------------------------------------------
    // Default positive world XYZ axes.
    //
    // These remain stationary even after an object-basis commit.
    // -----------------------------------------------------------------
    glLineWidth(3.0f);
    glBegin(GL_LINES);

    // World +X: red.
    glColor4f(1.0f, 0.0f, 0.0f, defaultAlpha);

    emitVector(vec3(axisLen, 0.0f, 0.0f));

    // World +Y: green.
    glColor4f(0.0f, 1.0f, 0.0f, defaultAlpha);
    emitVector(vec3(0.0f, axisLen, 0.0f));

    // World +Z: blue.
    glColor4f(0.0f, 0.0f, 1.0f, defaultAlpha);
    emitVector(vec3(0.0f, 0.0f, axisLen));

    glEnd();

    // Scale Whole and non-editing states use only the world axes.
    if (guideMode == VOLUME_AXIS_GUIDE_DEFAULT) {
        glLineWidth(1.0f);
        return;
    }

    // -----------------------------------------------------------------
    // Scale-axis guides.
    //
    // Scaling follows the effective local object basis:
    //
    //     effective basis =
    //         baked basis � editable rotation
    // -----------------------------------------------------------------
    if (scaleGuide) {

        vec3 selectedAxis(1.0f, 0.0f, 0.0f);
        vec4 positiveColor(1.0f, 0.0f, 0.0f, 1.0f);
        vec4 negativeColor(1.0f, 0.25f, 0.65f, 1.0f);

        switch (guideMode) {

        case VOLUME_AXIS_GUIDE_X:
            selectedAxis = effectiveBasis.xAxis;

            // +X red / -X pink.
            positiveColor =
                vec4(1.0f, 0.0f, 0.0f, 1.0f);

            negativeColor =
                vec4(1.0f, 0.25f, 0.65f, 1.0f);

            break;

        case VOLUME_AXIS_GUIDE_Y:
            selectedAxis = effectiveBasis.yAxis;

            // +Y green / -Y lime.
            positiveColor =
                vec4(0.0f, 1.0f, 0.0f, 1.0f);

            negativeColor =
                vec4(0.62f, 1.0f, 0.12f, 1.0f);
            break;

        default:
        case VOLUME_AXIS_GUIDE_Z:
            selectedAxis = effectiveBasis.zAxis;

            // +Z blue / -Z cyan.
            positiveColor = vec4(0.0f, 0.0f, 1.0f, 1.0f);
            negativeColor = vec4(0.0f, 1.0f, 1.0f, 1.0f);

            break;
        }

        const vec3 positive =
            selectedAxis * axisLen;

        const vec3 negative =
            -selectedAxis * axisLen;

        glLineWidth(5.0f);
        glBegin(GL_LINES);

        glColor4f(
            negativeColor.r,
            negativeColor.g,
            negativeColor.b,
            negativeColor.a
        );

        emitVector(negative);

        glColor4f(
            positiveColor.r,
            positiveColor.g,
            positiveColor.b,
            positiveColor.a
        );

        emitVector(positive);

        glEnd();

        glLineWidth(1.0f);
        return;
    }

    // -----------------------------------------------------------------
    // Rotation guides.
    //
    // Rotation axis:
    //     baked basis
    //
    // Rotated object vectors:
    //     effective basis
    // -----------------------------------------------------------------
    const vec3 bakedX =
        bakedBasis.xAxis * axisLen;

    const vec3 bakedY =
        bakedBasis.yAxis * axisLen;

    const vec3 bakedZ =
        bakedBasis.zAxis * axisLen;

    const vec3 effectiveX =
        effectiveBasis.xAxis * axisLen;

    const vec3 effectiveY =
        effectiveBasis.yAxis * axisLen;

    const vec3 effectiveZ =
        effectiveBasis.zAxis * axisLen;

    float activeAngleDeg = 0.0f;

    glLineWidth(5.0f);
    glBegin(GL_LINES);

    switch (guideMode) {

        // -------------------------------------------------------------
        // Pitch: rotate around baked local X.
        // -------------------------------------------------------------
    case VOLUME_AXIS_GUIDE_PITCH:
        activeAngleDeg = pitchDeg;

        // -X: pink.
        glColor4f(1.0f, 0.25f, 0.65f, 1.0f);
        emitVector(-bakedX);

        // +X: red.
        glColor4f(1.0f, 0.0f, 0.0f, 1.0f);
        emitVector(bakedX);

        // Effective +Y: dark green.
        glColor4f(0.0f, 0.48f, 0.12f, 1.0f);
        emitVector(effectiveY);

        // Effective +Z: cyan.
        glColor4f(0.0f, 1.0f, 1.0f, 1.0f);
        emitVector(effectiveZ);

        break;

        // -------------------------------------------------------------
        // Yaw: rotate around baked local Y.
        // -------------------------------------------------------------
    case VOLUME_AXIS_GUIDE_YAW:
        activeAngleDeg = yawDeg;

        // -Y: dark lime.
        glColor4f(0.18f, 0.62f, 0.08f, 1.0f);
        emitVector(-bakedY);

        // +Y: green.
        glColor4f(0.0f, 1.0f, 0.0f, 1.0f);
        emitVector(bakedY);

        // Effective +X: pink.
        glColor4f(1.0f, 0.25f, 0.65f, 1.0f);
        emitVector(effectiveX);

        // Effective +Z: cyan.
        glColor4f(0.0f, 1.0f, 1.0f, 1.0f);
        emitVector(effectiveZ);

        break;

        // -------------------------------------------------------------
        // Roll: rotate around baked local Z.
        // -------------------------------------------------------------
    default:
    case VOLUME_AXIS_GUIDE_ROLL:
        activeAngleDeg = rollDeg;

        // -Z: cyan.
        glColor4f(0.0f, 1.0f, 1.0f, 1.0f);
        emitVector(-bakedZ);

        // +Z: blue.
        glColor4f(0.0f, 0.0f, 1.0f, 1.0f);
        emitVector(bakedZ);

        // Effective +X: pink.
        glColor4f(1.0f, 0.25f, 0.65f, 1.0f);
        emitVector(effectiveX);

        // Effective +Y: dark green.
        glColor4f(0.0f, 0.48f, 0.12f, 1.0f);
        emitVector(effectiveY);

        break;
    }

    glEnd();

    // Draw the editable angular delta relative to the baked basis.
    drawRotationDeltaGuide(
        bakedBasis,
        guideMode,
        activeAngleDeg,
        axisLen
    );

    glLineWidth(1.0f);
}


void EuclidRenderer::setRadius(float* radiusData, int numParticles) {
    assert(m_bInitialized);

    if (!radiusData || numParticles <= 0) {
        m_numParticles = 0;
        return;
    }

    if (m_radCapacity < numParticles) {

        delete[] m_rad;

        m_rad = new float[numParticles];
        m_radCapacity = numParticles;
    }

    copy_n(radiusData, numParticles, m_rad);
    m_numParticles = numParticles;
}

void EuclidRenderer::setPositions(float* pos, int numParticles) {
    m_pos = pos;
    m_numParticles = numParticles;
}

void EuclidRenderer::setVertexBuffer(unsigned int vbo, int numParticles) {
    m_vbo = vbo;
    m_numParticles = numParticles;
}

// =============================================================================
// WORKSPACE GRID CONFIGURATION
// =============================================================================
EuclidRenderer::UniformGrid EuclidRenderer::workspaceGrid() const {

    const auto& spec = m_workspaceGrid;
    UniformGrid grid;

    grid.dimensions = ivec3(spec.dimension);
    grid.origin = vec3(spec.origin());
    grid.cellSize = vec3(spec.cellSize());
    grid.majorEvery = spec.majorEvery;

    return grid;
}

// =============================================================================
// STANDARD GRID_3D WORKSPACE DISPLAY
// =============================================================================
void EuclidRenderer::displayWorkspaceGrid3D() {
    if (!m_workspaceGrid.available())
        return;

    const auto grid = workspaceGrid();
    setGrid(
        grid.dimensions,
        grid.origin,
        grid.cellSize
    );

    setGridMode3D();

    setGridStyle(
        grid.majorEvery,
        false
    );

    setWorkspaceGridVisibility(
        true, // Boundary
        true, // Major grid
        false, // Minor grid
        true // Axes
    );

    displayGrid();
}

void EuclidRenderer::setGrid(
    const ivec3& gridDim,
    const vec3& worldOrigin,
    const vec3& cellSize) {

    m_gridDim = gridDim;
    m_gridOrigin = worldOrigin;
    m_cellSize = cellSize;
}

void EuclidRenderer::drawGridBoundary(const UniformGrid& grid) {

    const vec3 min = grid.origin;

    const vec3 max = grid.origin +
        vec3(grid.dimensions) * grid.cellSize;

    glUseProgram(0);
    glDisable(GL_TEXTURE_2D);

    glEnable(GL_BLEND);

    glBlendFunc(
        GL_SRC_ALPHA, 
        GL_ONE_MINUS_SRC_ALPHA
    );

    glLineWidth(2.0f);
    glColor4f(1.0f, 1.0f, 1.0f, 0.35f);

    glBegin(GL_LINES);

    // Bottom rectangle
    glVertex3f(min.x, min.y, min.z);
    glVertex3f(max.x, min.y, min.z);

    glVertex3f(max.x, min.y, min.z);
    glVertex3f(max.x, min.y, max.z);

    glVertex3f(max.x, min.y, max.z);
    glVertex3f(min.x, min.y, max.z);

    glVertex3f(min.x, min.y, max.z);
    glVertex3f(min.x, min.y, min.z);

    // Top rectangle
    glVertex3f(min.x, max.y, min.z);
    glVertex3f(max.x, max.y, min.z);

    glVertex3f(max.x, max.y, min.z);
    glVertex3f(max.x, max.y, max.z);

    glVertex3f(max.x, max.y, max.z);
    glVertex3f(min.x, max.y, max.z);

    glVertex3f(min.x, max.y, max.z);
    glVertex3f(min.x, max.y, min.z);

    // Verticle edges
    glVertex3f(min.x, min.y, min.z);
    glVertex3f(min.x, max.y, min.z);

    glVertex3f(max.x, min.y, min.z);
    glVertex3f(max.x, max.y, min.z);

    glVertex3f(max.x, min.y, max.z);
    glVertex3f(max.x, max.y, max.z);

    glVertex3f(min.x, min.y, max.z);
    glVertex3f(min.x, max.y, max.z);

    glEnd();
    glLineWidth(1.0f);
    glDisable(GL_BLEND);
}

void EuclidRenderer::drawGridAxes(const UniformGrid& grid) {

    const vec3 extent =
        vec3(grid.dimensions) * grid.cellSize;

    const float axisLength =
        0.20f * std::max({ extent.x, extent.y, extent.z });

    glUseProgram(0);
    glLineWidth(2.0f);
    
    glBegin(GL_LINES);

    // +X
    glColor4f(1.0f, 0.0f, 0.0f, 1.0f);

    glVertex3f(0.0f, 0.0f, 0.0f);
    glVertex3f(axisLength, 0.0f, 0.0f);
    
    // +Y
    glColor4f(0.0f, 1.0f, 0.0f, 1.0f);

    glVertex3f(0.0f, 0.0f, 0.0f);
    glVertex3f(0.0f, axisLength, 0.0f);

    // +Z
    glColor4f(0.0f, 0.0f, 1.0f, 1.0f);

    glVertex3f(0.0f, 0.0f, 0.0f);
    glVertex3f(0.0f, 0.0f, axisLength);

    glEnd();
    glLineWidth(1.0f);
}

void EuclidRenderer::drawGridPlane(
    const UniformGrid& grid,
    GridPlane plane,
    float planePosition,
    bool drawMinorLines) {

    drawGridPlaneLines(
        grid,
        plane,
        planePosition,
        drawMinorLines
    );
}

void EuclidRenderer::drawGridPlaneLines(
    const UniformGrid& grid,
    GridPlane plane,
    float planePosition,
    bool drawMinorLines) {

    const vec3 min = grid.origin;

    const vec3 max = grid.origin +
        vec3(grid.dimensions) * grid.cellSize;

    const int majorEvery =
        std::max(1, grid.majorEvery);

    glUseProgram(0);
    glDisable(GL_TEXTURE_2D);
    glEnable(GL_BLEND);

    glBlendFunc(
        GL_SRC_ALPHA,
        GL_ONE_MINUS_SRC_ALPHA
    );

    // =========================================================
    // GOLD DIAGNOSTIC SLICE OUTER BORDER
    // =========================================================
    glLineWidth(3.0f);
    glColor4f(1.0f, 1.0f, 1.0f, 0.90f);

    glBegin(GL_LINE_LOOP);

    switch (plane) {
    // --------------------------------
    // XY — constant Z
    // --------------------------------
    case GridPlane::PLANE_XY:
        
        glVertex3f(min.x, min.y, planePosition);
        glVertex3f(max.x, min.y, planePosition);
        glVertex3f(max.x, max.y, planePosition);
        glVertex3f(min.x, max.y, planePosition);

        break;

    // --------------------------------
    // XZ — constant Y
    // --------------------------------
    case GridPlane::PLANE_XZ:
        
        glVertex3f(min.x, planePosition, min.z);
        glVertex3f(max.x, planePosition, min.z);
        glVertex3f(max.x, planePosition, max.z);
        glVertex3f(min.x, planePosition, max.z);

        break;

    // --------------------------------
    // YZ — constant X
    // --------------------------------
    case GridPlane::PLANE_YZ:
        
        glVertex3f(planePosition, min.y, min.z);
        glVertex3f(planePosition, max.y, min.z);
        glVertex3f(planePosition, max.y, max.z);
        glVertex3f(planePosition, min.y, max.z);

        break;

    }

    glEnd();

    // =========================================================
    // GOLD DIAGNOSTIC SLICE MAJOR GRID
    //
    // Always visible.
    // =========================================================
    glLineWidth(2.0f);
    glColor4f(1.0f, 1.0f, 1.0f, 0.35f);

    glBegin(GL_LINES);
    switch (plane) {

    // ---------------------------------------------------------
    // XY — constant Z
    // ---------------------------------------------------------
    case GridPlane::PLANE_XY:

        // Y-parallel lines at major X positions.
        for (int xIdx = 0; xIdx <= grid.dimensions.x; xIdx++) {
            if ((xIdx % majorEvery) != 0)
                continue;

            const float x = min.x +
                static_cast<float>(xIdx) * grid.cellSize.x;

            glVertex3f(x, min.y, planePosition);
            glVertex3f(x, max.y, planePosition);
        }

        // X-parallel lines at major Y positions.
        for (int yIdx = 0; yIdx <= grid.dimensions.y; yIdx++) {
            if ((yIdx % majorEvery) != 0)
                continue;

            const float y = min.y +
                static_cast<float>(yIdx) * grid.cellSize.y;

            glVertex3f(min.x, y, planePosition);
            glVertex3f(max.x, y, planePosition);
        }

        break;

    // ---------------------------------------------------------
    // XZ — constant Y
    // ---------------------------------------------------------
    case GridPlane::PLANE_XZ:

        // Z-parallel lines at major X positions.
        for (int xIdx = 0; xIdx <= grid.dimensions.x; xIdx++) {
            if ((xIdx % majorEvery) != 0)
                continue;

            const float x = min.x +
                static_cast<float>(xIdx) * grid.cellSize.x;

            glVertex3f(x, planePosition, min.z);
            glVertex3f(x, planePosition, max.z);
        }


        // X-parallel lines at major Z positions.
        for (int zIdx = 0; zIdx <= grid.dimensions.z; zIdx++) {
            if ((zIdx % majorEvery) != 0)
                continue;

            const float z = min.z +
                static_cast<float>(zIdx) * grid.cellSize.z;

            glVertex3f(min.x, planePosition, z);
            glVertex3f(max.x, planePosition, z);
        }

        break;

    // ---------------------------------------------------------
    // YZ — constant X
    // ---------------------------------------------------------
    case GridPlane::PLANE_YZ:

        // Z-parallel lines at major Y positions.
        for (int yIdx = 0; yIdx <= grid.dimensions.y; yIdx++) {
            if ((yIdx % majorEvery) != 0)
                continue;

            const float y = min.y +
                static_cast<float>(yIdx) * grid.cellSize.y;

            glVertex3f(planePosition, y, min.z);
            glVertex3f(planePosition, y, max.z);
        }


        // Y-parallel lines at major Z positions.
        for (int zIdx = 0; zIdx <= grid.dimensions.z; zIdx++) {
            if ((zIdx % majorEvery) != 0)
                continue;

            const float z = min.z +
                static_cast<float>(zIdx) * grid.cellSize.z;

            glVertex3f(planePosition, min.y, z);
            glVertex3f(planePosition, max.y, z);
        }

        break;
    }

    glEnd();

    // =========================================================
    // OPTIONAL MINOR GRID
    //
    // GOLD:
    //     width = 1.0
    //     alpha = 0.08
    //
    // Layer-0 currently passes false, so these will normally
    // remain disabled during the idle diagnostic.
    // =========================================================
    if (drawMinorLines) {

        glLineWidth(1.0f);
        glColor4f(1.0f, 1.0f, 1.0f, 0.08f);
        glBegin(GL_LINES);

        switch (plane) {

        case GridPlane::PLANE_XY:

            for (int xIdx = 0; xIdx <= grid.dimensions.x; xIdx++) {
                if ((xIdx % majorEvery) == 0)
                    continue;

                const float x = min.x +
                    static_cast<float>(xIdx) * grid.cellSize.x;

                glVertex3f(x, min.y, planePosition);
                glVertex3f(x, max.y, planePosition);
            }

            for (int yIdx = 0; yIdx <= grid.dimensions.y; yIdx++) {
                if ((yIdx % majorEvery) == 0)
                    continue;


                const float y = min.y +
                    static_cast<float>(yIdx) * grid.cellSize.y;


                glVertex3f(min.x, y, planePosition);
                glVertex3f(max.x, y, planePosition);
            }

            break;


        case GridPlane::PLANE_XZ:

            for (int xIdx = 0; xIdx <= grid.dimensions.x; xIdx++) {
                if ((xIdx % majorEvery) == 0)
                    continue;


                const float x = min.x +
                    static_cast<float>(xIdx) * grid.cellSize.x;


                glVertex3f(x, planePosition, min.z);
                glVertex3f(x, planePosition, max.z);
            }


            for (int zIdx = 0; zIdx <= grid.dimensions.z; zIdx++) {
                if ((zIdx % majorEvery) == 0)
                    continue;


                const float z = min.z +
                    static_cast<float>(zIdx) * grid.cellSize.z;


                glVertex3f(
                    min.x,
                    planePosition,
                    z
                );

                glVertex3f(
                    max.x,
                    planePosition,
                    z
                );
            }

            break;


        case GridPlane::PLANE_YZ:

            for (int yIdx = 0; yIdx <= grid.dimensions.y; yIdx++) {
                if ((yIdx % majorEvery) == 0)
                    continue;

                const float y = min.y +
                    static_cast<float>(yIdx) * grid.cellSize.y;

                glVertex3f(planePosition, y, min.z);
                glVertex3f(planePosition, y, max.z);
            }


            for (int zIdx = 0; zIdx <= grid.dimensions.z; zIdx++) {
                if ((zIdx % majorEvery) == 0)
                    continue;

                const float z = min.z +
                    static_cast<float>(zIdx) * grid.cellSize.z;

                glVertex3f(planePosition, min.y, z);
                glVertex3f(planePosition, max.y, z);
            }

            break;
        }

        glEnd();
    }

    glLineWidth(1.0f);
    glDisable(GL_BLEND);
}

void EuclidRenderer::drawUniformGrid(
    const UniformGrid& grid,
    const GridDisplay& display) {

    // ---------------------------------------------------------
    // Validate grid.
    // ---------------------------------------------------------
    if (grid.dimensions.x <= 0 ||
        grid.dimensions.y <= 0 ||
        grid.dimensions.z <= 0) return;

    const vec3 min = grid.origin;

    const vec3 max = grid.origin +
        vec3(grid.dimensions) * grid.cellSize;

    const int majorEvery =
        std::max(1, grid.majorEvery);

    // ---------------------------------------------------------
    // Outer workspace boundary.
    // ---------------------------------------------------------
    if (display.boundary)
        drawGridBoundary(grid);

    // ---------------------------------------------------------
    // World-reference axes.
    // ---------------------------------------------------------
    if (display.axes)
        drawGridAxes(grid);

    glUseProgram(0);
    glDisable(GL_TEXTURE_2D);
    glEnable(GL_BLEND);

    glBlendFunc(
        GL_SRC_ALPHA,
        GL_ONE_MINUS_SRC_ALPHA
    );

    // =========================================================
    // MAJOR 3D LATTICE
    //
    // at every major-grid intersection.
    //
    // This creates a true sparse 3D volume instead of three
    // intersecting center planes.
    // =========================================================
    if (display.majorGrid) {

        glLineWidth(1.0f);
        glColor4f(1.0f, 1.0f, 1.0f, 0.12f);

        glBegin(GL_LINES);

        // -----------------------------------------------------
        // X-parallel lines.
        //
        // Sweep major Y and Z intersections.
        // -----------------------------------------------------
        for (int yIdx = 0; yIdx <= grid.dimensions.y; yIdx++) {
            if ((yIdx % majorEvery) != 0)
                continue;

            const float y = min.y +
                static_cast<float>(yIdx) * grid.cellSize.y;

            for (int zIdx = 0; zIdx <= grid.dimensions.z; zIdx++) {
                if ((zIdx % majorEvery) != 0)
                    continue;

                const float z = min.z +
                    static_cast<float>(zIdx) * grid.cellSize.z;

                glVertex3f(min.x, y, z);
                glVertex3f(max.x, y, z);

            }
        }

        // -----------------------------------------------------
        // Y-parallel lines.
        //
        // Sweep major X and Z intersections.
        // -----------------------------------------------------
        for (int xIdx = 0; xIdx <= grid.dimensions.x; xIdx++) {
            if ((xIdx % majorEvery) != 0)
                continue;

            const float x = min.x +
                static_cast<float>(xIdx) * grid.cellSize.x;

            for (int zIdx = 0; zIdx <= grid.dimensions.z; zIdx++) {
                if ((zIdx % majorEvery) != 0)
                    continue;

                const float z = min.z +
                    static_cast<float>(zIdx) * grid.cellSize.z;

                glVertex3f(x, min.y, z);
                glVertex3f(x, max.y, z);
            }
        }

        // -----------------------------------------------------
        // Z-parallel lines.
        //
        // Sweep major X and Y intersections.
        // -----------------------------------------------------
        for (int xIdx = 0; xIdx <= grid.dimensions.x; xIdx++) {
            if ((xIdx % majorEvery) != 0)
                continue;

            const float x = min.x +
                static_cast<float>(xIdx) * grid.cellSize.x;

            for (int yIdx = 0; yIdx <= grid.dimensions.y; yIdx++) {
                if ((yIdx % majorEvery) != 0)
                    continue;

                const float y = min.y +
                    static_cast<float>(yIdx) * grid.cellSize.y;

                glVertex3f(x, y, min.z);
                glVertex3f(x, y, max.z);
            }
        }

        glEnd();
    }

    // =========================================================
    // OPTIONAL MINOR 3D LATTICE
    //
    // Normally disabled in Layer-0 idle mode.
    //
    // Kept generic because future workspaces may request the
    // complete collision-cell lattice.
    // =========================================================
    if (display.minorGrid) {

        glLineWidth(1.0f);
        glColor4f(1.0f, 1.0f, 1.0f, 0.04f);

        glBegin(GL_LINES);

        // X-parallel dense lines.
        for (int yIdx = 0; yIdx <= grid.dimensions.y; yIdx++) {

            const float y = min.y +
                static_cast<float>(yIdx) * grid.cellSize.y;

            for (int zIdx = 0; zIdx <= grid.dimensions.z; zIdx++) {

                const float z = min.z +
                    static_cast<float>(zIdx) * grid.cellSize.z;

                glVertex3f(min.x ,y, z);
                glVertex3f(max.x, y, z);
            }
        }

        // Y-parallel dense lines.
        for (int xIdx = 0; xIdx <= grid.dimensions.x; xIdx++) {

            const float x = min.x +
                static_cast<float>(xIdx) * grid.cellSize.x;

            for (int zIdx = 0; zIdx <= grid.dimensions.z; zIdx++) {

                const float z = min.z +
                    static_cast<float>(zIdx) * grid.cellSize.z;

                glVertex3f(x, min.y, z);
                glVertex3f(x, max.y, z);
            }
        }

        // Z-parallel dense lines.
        for (int xIdx = 0; xIdx <= grid.dimensions.x; xIdx++) {

            const float x = min.x +
                static_cast<float>(xIdx) * grid.cellSize.x;

            for (int yIdx = 0; yIdx <= grid.dimensions.y; yIdx++) {

                const float y = min.y +
                    static_cast<float>(yIdx) * grid.cellSize.y;

                glVertex3f(x, y, min.z);
                glVertex3f(x, y, max.z);
            }
        }

        glEnd();
    }

    glLineWidth(1.0f);
    glDisable(GL_BLEND);
}

void EuclidRenderer::drawWireCube(
    const vec3& center,
    const vec3& halfExtent) {

    const vec3 min =
        center - halfExtent;

    const vec3 max =
        center + halfExtent;

    glUseProgram(0);
    glEnable(GL_BLEND);

    glBlendFunc(
        GL_SRC_ALPHA,
        GL_ONE_MINUS_SRC_ALPHA
    );

    glLineWidth(2.0f);
    glColor4f(0.85f, 0.95f, 1.0f, 0.90f);

    glBegin(GL_LINES);

    // Bottom
    glVertex3f(min.x, min.y, min.z);
    glVertex3f(max.x, min.y, min.z);

    glVertex3f(max.x, min.y, min.z);
    glVertex3f(max.x, min.y, max.z);

    glVertex3f(max.x, min.y, max.z);
    glVertex3f(min.x, min.y, max.z);

    glVertex3f(min.x, min.y, max.z);
    glVertex3f(min.x, min.y, min.z);

    // Top
    glVertex3f(min.x, max.y, min.z);
    glVertex3f(max.x, max.y, min.z);

    glVertex3f(max.x, max.y, min.z);
    glVertex3f(max.x, max.y, max.z);

    glVertex3f(max.x, max.y, max.z);
    glVertex3f(min.x, max.y, max.z);

    glVertex3f(min.x, max.y, max.z);
    glVertex3f(min.x, max.y, min.z);

    // Vertical
    glVertex3f(min.x, min.y, min.z);
    glVertex3f(min.x, max.y, min.z);

    glVertex3f(max.x, min.y, min.z);
    glVertex3f(max.x, max.y, min.z);

    glVertex3f(max.x, min.y, max.z);
    glVertex3f(max.x, max.y, max.z);

    glVertex3f(min.x, min.y, max.z);
    glVertex3f(min.x, max.y, max.z);

    glEnd();
    
    glLineWidth(1.0f);
	glDisable(GL_BLEND);
}

void EuclidRenderer::drawUniformGridZRange(
    const UniformGrid& grid,
    float visibleMinZ,
    float visibleMaxZ,
    const GridDisplay& display) {

    if (grid.dimensions.x <= 0 || grid.dimensions.y <= 0 ||
        grid.dimensions.z <= 0) return;

    const vec3 min = grid.origin;
    const vec3 max = grid.origin + vec3(grid.dimensions) * grid.cellSize;
    visibleMinZ = std::max(min.z, std::min(max.z, visibleMinZ));
    visibleMaxZ = std::max(min.z, std::min(max.z, visibleMaxZ));
    if (visibleMaxZ - visibleMinZ <= 0.00001f) return;

    // Preserve the exact established full-grid path at the endpoint.
    if (visibleMinZ <= min.z + 0.00001f &&
        visibleMaxZ >= max.z - 0.00001f) {
        drawUniformGrid(grid, display);
        return;
    }

    if (display.boundary) {
        const vec3 clippedCenter(
            0.5f * (min.x + max.x),
            0.5f * (min.y + max.y),
            0.5f * (visibleMinZ + visibleMaxZ));
        const vec3 clippedHalfExtent(
            0.5f * (max.x - min.x),
            0.5f * (max.y - min.y),
            0.5f * (visibleMaxZ - visibleMinZ));
        drawWireCube(clippedCenter, clippedHalfExtent);
    }

    // The positive axes are meaningful only while their origin remains
    // inside the clipped interval.
    if (display.axes && visibleMinZ <= 0.0f && visibleMaxZ >= 0.0f)
        drawGridAxes(grid);

    const int majorEvery = std::max(1, grid.majorEvery);
    glUseProgram(0);
    glDisable(GL_TEXTURE_2D);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);

    const auto drawLattice = [&](bool majorOnly) {
        for (int yIdx = 0; yIdx <= grid.dimensions.y; yIdx++) {

            if (majorOnly && (yIdx % majorEvery) != 0) continue;
            const float y = min.y + static_cast<float>(yIdx) * grid.cellSize.y;

            for (int zIdx = 0; zIdx <= grid.dimensions.z; zIdx++) {

                if (majorOnly && (zIdx % majorEvery) != 0) continue;
                const float z = min.z + static_cast<float>(zIdx) * grid.cellSize.z;

                if (z < visibleMinZ || z > visibleMaxZ) continue;
                glVertex3f(min.x, y, z);
                glVertex3f(max.x, y, z);
            }
        }
        for (int xIdx = 0; xIdx <= grid.dimensions.x; xIdx++) {

            if (majorOnly && (xIdx % majorEvery) != 0) continue;
            const float x = min.x + static_cast<float>(xIdx) * grid.cellSize.x;

            for (int zIdx = 0; zIdx <= grid.dimensions.z; zIdx++) {

                if (majorOnly && (zIdx % majorEvery) != 0) continue;
                const float z = min.z + static_cast<float>(zIdx) * grid.cellSize.z;

                if (z < visibleMinZ || z > visibleMaxZ) continue;
                glVertex3f(x, min.y, z);
                glVertex3f(x, max.y, z);
            }
        }
        for (int xIdx = 0; xIdx <= grid.dimensions.x; xIdx++) {

            if (majorOnly && (xIdx % majorEvery) != 0) continue;
            const float x = min.x + static_cast<float>(xIdx) * grid.cellSize.x;

            for (int yIdx = 0; yIdx <= grid.dimensions.y; yIdx++) {

                if (majorOnly && (yIdx % majorEvery) != 0) continue;
                const float y = min.y + static_cast<float>(yIdx) * grid.cellSize.y;
                glVertex3f(x, y, visibleMinZ);
                glVertex3f(x, y, visibleMaxZ);
            }
        }
    };

    if (display.majorGrid) {
        glLineWidth(1.0f);
        glColor4f(1.0f, 1.0f, 1.0f, 0.12f);
        glBegin(GL_LINES); drawLattice(true); glEnd();
    }
    if (display.minorGrid) {
        glLineWidth(1.0f);
        glColor4f(1.0f, 1.0f, 1.0f, 0.04f);
        glBegin(GL_LINES); drawLattice(false); glEnd();
    }

    glLineWidth(1.0f);
    glDisable(GL_BLEND);
}

void EuclidRenderer::_initGL() {

    // ---------------------------------------------------------
    // Particle sphere shader.
    // ---------------------------------------------------------
    m_program0 =
        _compileProgram(
            vertexShader,
            spherePixelShader,
            "radius",
            "particle sphere"
        );

    // ---------------------------------------------------------
    // Particle selection/highlight shader.
    // ---------------------------------------------------------
    m_program1 =
        _compileProgram(
            lightVertShader,
            lightFragShader,
            "radius",
            "particle highlight"
        );

    // ---------------------------------------------------------
    // OBJ triangle mesh shader.
    // ---------------------------------------------------------
    m_meshProgram =
        _compileProgram(
            modelVertexShader,
            modelFragmentShader,
            "normal",
            "OBJ mesh"
        );

    m_meshColorLocation = -1;
    m_meshLightDirLocation = -1;
    m_meshAmbientLocation = -1;
    m_meshTexcoordAttributeLocation = -1;
    m_meshSamplerLocation = -1;
    m_meshUseTextureLocation = -1;
    m_meshAlphaMaskLocation = -1;
    m_meshAlphaCutoffLocation = -1;
    m_meshEmissiveSamplerLocation = -1;
    m_meshUseEmissiveLocation = -1;
    m_meshEmissiveFactorLocation = -1;
    m_meshEmissiveIntensityLocation = -1;

    if (m_meshProgram) {

        m_meshColorLocation =
            glGetUniformLocation(
                m_meshProgram,
                "uColor"
            );

        m_meshLightDirLocation =
            glGetUniformLocation(
                m_meshProgram,
                "uLightDir"
            );

        m_meshAmbientLocation =
            glGetUniformLocation(
                m_meshProgram,
                "uAmbient"
            );

        m_meshTexcoordAttributeLocation =
            glGetAttribLocation(m_meshProgram, "texcoord");
        m_meshSamplerLocation =
            glGetUniformLocation(m_meshProgram, "uBaseColorTexture");
        m_meshUseTextureLocation =
            glGetUniformLocation(m_meshProgram, "uUseBaseColorTexture");
        m_meshAlphaMaskLocation =
            glGetUniformLocation(m_meshProgram, "uAlphaMask");
        m_meshAlphaCutoffLocation =
            glGetUniformLocation(m_meshProgram, "uAlphaCutoff");
        m_meshEmissiveSamplerLocation =
            glGetUniformLocation(m_meshProgram, "uEmissiveTexture");
        m_meshUseEmissiveLocation =
            glGetUniformLocation(m_meshProgram, "uUseEmissiveTexture");
        m_meshEmissiveFactorLocation =
            glGetUniformLocation(m_meshProgram, "uEmissiveFactor");
        m_meshEmissiveIntensityLocation =
            glGetUniformLocation(m_meshProgram, "uEmissiveIntensity");

        if (m_meshColorLocation < 0) {
            printf(
                "[EuclidRenderer] WARNING: OBJ mesh shader "
                "uniform uColor was not found.\n"
            );
        }

        if (m_meshLightDirLocation < 0) {
            printf(
                "[EuclidRenderer] WARNING: OBJ mesh shader "
                "uniform uLightDir was not found.\n"
            );
        }

        if (m_meshAmbientLocation < 0) {
            printf(
                "[EuclidRenderer] WARNING: OBJ mesh shader "
                "uniform uAmbient was not found.\n"
            );
        }

        // Establish safe defaults. These values remain stored
        // in the program until the future mesh draw path changes them.
        glUseProgram(m_meshProgram);

        if (m_meshColorLocation >= 0) {
            glUniform4f(
                m_meshColorLocation,
                1.0f,
                0.0f,
                0.0f,
                1.0f
            );
        }

        if (m_meshLightDirLocation >= 0) {
            glUniform3f(
                m_meshLightDirLocation,
                m_globalLightDir.x, m_globalLightDir.y, m_globalLightDir.z
            );
        }

        if (m_meshAmbientLocation >= 0) {
            glUniform1f(
                m_meshAmbientLocation,
                0.18f
            );
        }
        if (m_meshSamplerLocation >= 0) glUniform1i(m_meshSamplerLocation, 0);
        if (m_meshUseTextureLocation >= 0) glUniform1i(m_meshUseTextureLocation, 0);
        if (m_meshAlphaMaskLocation >= 0) glUniform1i(m_meshAlphaMaskLocation, 0);
        if (m_meshAlphaCutoffLocation >= 0) glUniform1f(m_meshAlphaCutoffLocation, 0.5f);

        glUseProgram(0);

        printf(
            "[EuclidRenderer] OBJ mesh shader uniforms: "
            "color=%d lightDir=%d ambient=%d texcoord=%d sampler=%d\n",
            m_meshColorLocation,
            m_meshLightDirLocation,
            m_meshAmbientLocation,
            m_meshTexcoordAttributeLocation,
            m_meshSamplerLocation
        );
    }

    glClampColorARB(
        GL_CLAMP_VERTEX_COLOR_ARB,
        GL_FALSE
    );

    glClampColorARB(
        GL_CLAMP_FRAGMENT_COLOR_ARB,
        GL_FALSE
    );
}

void EuclidRenderer::_initialize() {
    assert(!m_bInitialized);

    if (!m_radVBO) {
        glGenBuffers(1, &m_radVBO);
    }

    if (!m_particlePosVBO) {
        glGenBuffers(1, &m_particlePosVBO);
    }

    if (!m_particleRadVBO) {
        glGenBuffers(1, &m_particleRadVBO);
    }

    if (!m_particleColorVBO) {
        glGenBuffers(1, &m_particleColorVBO);
    }

    m_bInitialized = true;
}

void EuclidRenderer::_drawPoints(bool useColorBuffer) {
    glBindBufferARB(GL_ARRAY_BUFFER_ARB, m_vbo);

    glVertexPointer(4, GL_FLOAT, 0, 0);
    glEnableClientState(GL_VERTEX_ARRAY);

    glBindBufferARB(GL_ARRAY_BUFFER_ARB, m_radVBO);

    glEnableVertexAttribArrayARB(1);
    glVertexAttribPointerARB(1, 1, GL_FLOAT, GL_FALSE, 0, 0);

    const bool useColors = useColorBuffer && (m_colorVBO != 0);

    if (useColors) {
        glBindBufferARB(GL_ARRAY_BUFFER_ARB, m_colorVBO);

        glColorPointer(4, GL_FLOAT, 0, 0);
        glEnableClientState(GL_COLOR_ARRAY);
    }

    glDrawArrays(GL_POINTS, 0, m_numParticles);

    glDisableClientState(GL_VERTEX_ARRAY);
    glDisableVertexAttribArrayARB(1);

    if (useColors) {
        glDisableClientState(GL_COLOR_ARRAY);
    }

    glBindBufferARB(GL_ARRAY_BUFFER_ARB, 0);
}

void EuclidRenderer::display(DisplayMode mode) {
    switch (mode) {

    case PARTICLE_POINTS: {
        glColor3f(1, 1, 1);
        glPointSize(m_pointSize);
        _drawPoints();
        break;
    }
    default:
    case PARTICLE_SPHERES: {
        glEnable(GL_POINT_SPRITE_ARB);
        glTexEnvi(GL_POINT_SPRITE_ARB, GL_COORD_REPLACE_ARB, GL_TRUE);

        glEnable(GL_VERTEX_PROGRAM_POINT_SIZE_NV);
        glDepthMask(GL_TRUE);

        glEnable(GL_DEPTH_TEST);

        glUseProgram(m_program0);
        glUniform3fv(glGetUniformLocation(m_program0, "uLightDir"), 1, &m_globalLightDir.x);
        glUniform1f(glGetUniformLocation(m_program0, "pointScale"),
            m_window_h / tanf(m_fov * 0.5f * (float)M_PI / 180.0f));

        vector<float> radii(m_numParticles);
        for (int i = 0; i < m_numParticles; i++) {

            radii[i] = m_rad[i];
        }

        glBindBuffer(GL_ARRAY_BUFFER, m_radVBO);

        glBufferData(GL_ARRAY_BUFFER,
            m_numParticles * sizeof(float),
            radii.data(),
            GL_STATIC_DRAW);

        glBindBuffer(GL_ARRAY_BUFFER, 0);

        glColor3f(1, 1, 1);
        _drawPoints();

        if (m_particleHighlighted && m_program1) {
            glEnable(GL_BLEND);
            glBlendFunc(GL_SRC_ALPHA, GL_ONE);

            glUseProgram(m_program1);
            glUniform1f(
                glGetUniformLocation(m_program1, "pointScale"),
                m_window_h / tanf(m_fov * 0.5f * (float)M_PI / 180.0f)
            );

            vector<float> highlightRadii(m_numParticles);
            for (int i = 0; i < m_numParticles; i++) {
                highlightRadii[i] = m_rad[i] * m_particleHighlightScale;
            }

            glBindBuffer(GL_ARRAY_BUFFER, m_radVBO);
            glBufferData(
                GL_ARRAY_BUFFER,
                m_numParticles * sizeof(float),
                highlightRadii.data(),
                GL_STATIC_DRAW
            );
            glBindBuffer(GL_ARRAY_BUFFER, 0);

            glColor4f(1.0f, 0.35f, 0.05f, 0.85f);
            _drawPoints(false);

            glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
        }

        glUseProgram(0);
        glDisable(GL_POINT_SPRITE_ARB);

        break;
    }

    }
}

void EuclidRenderer::drawActiveVoxelCellWire(
    uint voxelID,
    int gridX,
    int gridY,
    int gridZ) {

    const uint gx = static_cast<uint>(gridX);
    const uint gy = static_cast<uint>(gridY);

    const uint x = voxelID % gx;
    const uint y = (voxelID / gx) % gy;
    const uint z = voxelID / (gx * gy);

    const float sx = static_cast<float>(gridX) * 0.5f;
    const float sy = static_cast<float>(gridY) * 0.5f;
    const float sz = static_cast<float>(gridZ) * 0.5f;

    const float x0 = -sx + static_cast<float>(x);
    const float y0 = -sy + static_cast<float>(y);
    const float z0 = -sz + static_cast<float>(z);

    const float x1 = x0 + 1.0f;
    const float y1 = y0 + 1.0f;
    const float z1 = z0 + 1.0f;

    glBegin(GL_LINES);

    // bottom
    glVertex3f(x0, y0, z0); glVertex3f(x1, y0, z0);
    glVertex3f(x1, y0, z0); glVertex3f(x1, y1, z0);
    glVertex3f(x1, y1, z0); glVertex3f(x0, y1, z0);
    glVertex3f(x0, y1, z0); glVertex3f(x0, y0, z0);

    // top
    glVertex3f(x0, y0, z1); glVertex3f(x1, y0, z1);
    glVertex3f(x1, y0, z1); glVertex3f(x1, y1, z1);
    glVertex3f(x1, y1, z1); glVertex3f(x0, y1, z1);
    glVertex3f(x0, y1, z1); glVertex3f(x0, y0, z1);

    // verticals
    glVertex3f(x0, y0, z0); glVertex3f(x0, y0, z1);
    glVertex3f(x1, y0, z0); glVertex3f(x1, y0, z1);
    glVertex3f(x1, y1, z0); glVertex3f(x1, y1, z1);
    glVertex3f(x0, y1, z0); glVertex3f(x0, y1, z1);

    glEnd();
}

// --- <TESSERACT OBJECT> ---
void EuclidRenderer::displayGrid() {
    if (!m_gridEnabled) return;

    if (m_gridDim.x <= 0 ||
        m_gridDim.y <= 0 ||
        m_gridDim.z <= 0) return;

    glUseProgram(0);
    glDisable(GL_POINT_SPRITE_ARB);
    glDisable(GL_TEXTURE_2D);

    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);

    const vec3 mn = m_gridOrigin;
    const vec3 mx = m_gridOrigin + vec3(
        m_cellSize.x * (float)m_gridDim.x,
        m_cellSize.y * (float)m_gridDim.y,
        m_cellSize.z * (float)m_gridDim.z
    );

    // Axes at origin
    if (m_drawAxes)
        drawAxes();

    const int major =
        std::max(1, m_workspaceGrid.majorEvery);

    if (m_gridMode == GRID_3D) {
        // bounding box
        if (m_drawBoundaryGrid) {
            glLineWidth(2.0f);
            glColor4f(1, 1, 1, 0.35f);
            RenderUtils::draw_aabb_wire(mn, mx);
        }

        // major lattice (sparse)
        if (m_drawMajorGrid) {
            glLineWidth(1.0f);
            glColor4f(1, 1, 1, 0.12f);

            glBegin(GL_LINES);

            // X-parallel
            for (int yi = 0; yi <= m_gridDim.y; yi++) {
                if (!RenderUtils::is_major(yi, major))
                    continue;

                float y = mn.y +
                    yi * m_cellSize.y;

                for (int zi = 0; zi <= m_gridDim.z; zi++) {
                    if (!RenderUtils::is_major(zi, major))
                        continue;

                    float z = mn.z +
                        zi * m_cellSize.z;

                    glVertex3f(mn.x, y, z);
                    glVertex3f(mx.x, y, z);
                }
            }

            // Y-parallel
            for (int xi = 0; xi <= m_gridDim.x; xi++) {
                if (!RenderUtils::is_major(xi, major))
                    continue;

                float x = mn.x +
                    xi * m_cellSize.x;

                for (int zi = 0; zi <= m_gridDim.z; zi++) {
                    if (!RenderUtils::is_major(zi, major))
                        continue;

                    float z = mn.z +
                        zi * m_cellSize.z;

                    glVertex3f(x, mn.y, z);
                    glVertex3f(x, mx.y, z);
                }
            }

            // Z-parallel
            for (int xi = 0; xi <= m_gridDim.x; xi++) {
                if (!RenderUtils::is_major(xi, major))
                    continue;

                float x = mn.x +
                    xi * m_cellSize.x;

                for (int yi = 0; yi <= m_gridDim.y; yi++) {
                    if (!RenderUtils::is_major(yi, major))
                        continue;

                    float y = mn.y +
                        yi * m_cellSize.y;

                    glVertex3f(x, y, mn.z);
                    glVertex3f(x, y, mx.z);
                }
            }

            glEnd();
        }

        // optional minor grid (dense)
        if (m_drawMinorGrid) {

            glLineWidth(1.0f);
            glColor4f(1, 1, 1, 0.04f);

            glBegin(GL_LINES);

            for (int yi = 0; yi <= m_gridDim.y; yi++) {

                float y = mn.y +
                    yi * m_cellSize.y;

                for (int zi = 0; zi <= m_gridDim.z; zi++) {

                    float z = mn.z +
                        zi * m_cellSize.z;

                    glVertex3f(mn.x, y, z);
                    glVertex3f(mx.x, y, z);
                }
            }

            for (int xi = 0; xi <= m_gridDim.x; xi++) {

                float x = mn.x +
                    xi * m_cellSize.x;

                for (int zi = 0; zi <= m_gridDim.z; zi++) {

                    float z = mn.z +
                        zi * m_cellSize.z;

                    glVertex3f(x, mn.y, z);
                    glVertex3f(x, mx.y, z);
                }
            }

            for (int xi = 0; xi <= m_gridDim.x; xi++) {

                float x = mn.x +
                    xi * m_cellSize.x;

                for (int yi = 0; yi <= m_gridDim.y; yi++) {

                    float y = mn.y +
                        yi * m_cellSize.y;

                    glVertex3f(x, y, mn.z);
                    glVertex3f(x, y, mx.z);
                }
            }

            glEnd();
        }
    }
    else {
        // =========================================================
        // 2D DIAGNOSTIC SLICE
        //
        // Boundary and major lines are always visible.
        // Minor collision-cell lines are optional.
        // =========================================================
        if (m_workPlane == PLANE_XY) {

            const int mid = m_gridDim.z / 2;

            const int sliceIndex =
                RenderUtils::clampi(
                    mid + m_sliceOffset,
                    0,
                    m_gridDim.z
                );

            const float z =
                mn.z + sliceIndex * m_cellSize.z;

            // -----------------------------------------------------
            // Plane boundary — always visible.
            // -----------------------------------------------------
            glLineWidth(3.0f);
            glColor4f(1.0f, 1.0f, 1.0f, 0.90f);

            RenderUtils::draw_rect_wire_xy(
                mn.x,
                mn.y,
                mx.x,
                mx.y,
                z
            );

            // -----------------------------------------------------
            // Major grid lines — always visible.
            // -----------------------------------------------------
            glLineWidth(2.0f);
            glColor4f(1.0f, 1.0f, 1.0f, 0.35f);

            glBegin(GL_LINES);

            for (int xi = 0; xi <= m_gridDim.x; xi++) {
                if (!RenderUtils::is_major(xi, major))
                    continue;

                const float x =
                    mn.x + xi * m_cellSize.x;

                glVertex3f(x, mn.y, z);
                glVertex3f(x, mx.y, z);
            }

            for (int yi = 0; yi <= m_gridDim.y; yi++) {
                if (!RenderUtils::is_major(yi, major))
                    continue;

                const float y =
                    mn.y + yi * m_cellSize.y;

                glVertex3f(mn.x, y, z);
                glVertex3f(mx.x, y, z);
            }

            glEnd();

            if (m_drawMinorGrid) {

                glLineWidth(1.0f);
                glColor4f(1, 1, 1, 0.08f);

                glBegin(GL_LINES);

                for (int xi = 0; xi <= m_gridDim.x; xi++) {
                    // Major lines where already rendered above
                    if (RenderUtils::is_major(xi, major))
                        continue;

                    const float x =
                        mn.x + xi * m_cellSize.x;

                    glVertex3f(x, mn.y, z);
                    glVertex3f(x, mx.y, z);
                }

                for (int yi = 0; yi <= m_gridDim.y; yi++) {
                    if (RenderUtils::is_major(yi, major))
                        continue;

                    const float y =
                        mn.y + yi * m_cellSize.y;

                    glVertex3f(mn.x, y, z);
                    glVertex3f(mx.x, y, z);
                }

                glEnd();
            }
        }
        else if (m_workPlane == PLANE_XZ) {

            const int mid = m_gridDim.y / 2;

            const int sliceIndex =
                RenderUtils::clampi(
                    mid + m_sliceOffset,
                    0,
                    m_gridDim.y
                );

            const float y = mn.y +
                sliceIndex * m_cellSize.y;

            // Plane boundary — always visible.
            glLineWidth(3.0f);
            glColor4f(1.0f, 1.0f, 1.0f, 0.90f);

            RenderUtils::draw_rect_wire_xz(
                mn.x,
                mn.z,
                mx.x,
                mx.z,
                y
            );

            // Major grid lines — always visible.
            glLineWidth(2.0f);
            glColor4f(1.0f, 1.0f, 1.0f, 0.35f);

            glBegin(GL_LINES);

            for (int xi = 0; xi <= m_gridDim.x; ++xi) {
                if (!RenderUtils::is_major(xi, major))
                    continue;


                const float x =
                    mn.x + xi * m_cellSize.x;

                glVertex3f(x, y, mn.z);
                glVertex3f(x, y, mx.z);
            }

            for (int zi = 0; zi <= m_gridDim.z; ++zi) {
                if (!RenderUtils::is_major(zi, major))
                    continue;


                const float z =
                    mn.z + zi * m_cellSize.z;

                glVertex3f(mn.x, y, z);
                glVertex3f(mx.x, y, z);
            }

            glEnd();

            if (m_drawMinorGrid) {

                glLineWidth(1.0f);
                glColor4f(1, 1, 1, 0.08f);

                glBegin(GL_LINES);

                for (int xi = 0; xi <= m_gridDim.x; xi++) {
                    if (RenderUtils::is_major(xi, major))
                        continue;

                    const float x =
                        mn.x + xi * m_cellSize.x;

                    glVertex3f(x, y, mn.z);
                    glVertex3f(x, y, mx.z);
                }

                for (int zi = 0; zi <= m_gridDim.z; zi++) {
                    if (RenderUtils::is_major(zi, major))
                        continue;

                    const float z =
                        mn.z + zi * m_cellSize.z;

                    glVertex3f(mn.x, y, z);
                    glVertex3f(mx.x, y, z);
                }

                glEnd();
            }
        }
        else if (m_workPlane == PLANE_YZ) {

            const int mid = m_gridDim.x / 2;

            const int sliceIndex =
                RenderUtils::clampi(mid + m_sliceOffset, 0, m_gridDim.x);

            const float x = mn.x +
                sliceIndex * m_cellSize.x;

            // Plane boundary — always visible.
            glLineWidth(3.0f);
            glColor4f(1.0f, 1.0f, 1.0f, 0.90f);

            RenderUtils::draw_rect_wire_yz(
                mn.y,
                mn.z,
                mx.y,
                mx.z,
                x
            );

            // Major grid lines — always visible.
            glLineWidth(2.0f);
            glColor4f(1.0f, 1.0f, 1.0f, 0.35f);

            glBegin(GL_LINES);

            for (int yi = 0; yi <= m_gridDim.y; yi++) {
                if (!RenderUtils::is_major(yi, major))
                    continue;


                const float y =
                    mn.y + yi * m_cellSize.y;

                glVertex3f(x, y, mn.z);
                glVertex3f(x, y, mx.z);
            }

            for (int zi = 0; zi <= m_gridDim.z; zi++) {
                if (!RenderUtils::is_major(zi, major))
                    continue;


                const float z =
                    mn.z + zi * m_cellSize.z;

                glVertex3f(x, mn.y, z);
                glVertex3f(x, mx.y, z);
            }

            glEnd();

            if (m_drawMinorGrid) {
                glLineWidth(1.0f);
                glColor4f(1, 1, 1, 0.18f);

                glBegin(GL_LINES);

                for (int yi = 0; yi <= m_gridDim.y; yi++) {
                    if (!RenderUtils::is_major(yi, major))
                        continue;

                    const float y =
                        mn.y + yi * m_cellSize.y;

                    glVertex3f(x, y, mn.z);
                    glVertex3f(x, y, mx.z);
                }

                for (int zi = 0; zi <= m_gridDim.z; zi++) {
                    if (!RenderUtils::is_major(zi, major))
                        continue;

                    const float z =
                        mn.z + zi * m_cellSize.z;

                    glVertex3f(x, mn.y, z);
                    glVertex3f(x, mx.y, z);
                }

                glEnd();
            }
        }
    }

    glDisable(GL_BLEND);
    glLineWidth(1.0f);
}
// --- <\TESSERACT OBJECT> ---

void EuclidRenderer::displayParticleWorkspace(
    float thetaRad,
    float phiRad,
    float zs,
    int workplaneSlice,
    bool showWorkplane,
    bool selected,
    bool hoverValid,
    float hoverX,
    float hoverY,
    bool useMeshRender,
    bool fillMeshBounds,
    bool wireframe,
    bool showCollisionProxy,
    bool showRenderCage,
    const float3* jointOffset,
    const float3* meshOffset,
    const SubLinkMeshPreview* attachments,
    size_t attachmentCount,
    const SubLinkEmitterPreview* emitters,
    size_t emitterCount) {

    if (!m_psystem) return;

    glViewport(0, 0, m_window_w, m_window_h);

    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();

    const float aspect = (m_window_h > 0)
        ? static_cast<float>(m_window_w) / static_cast<float>(m_window_h)
        : 1.0f;

    gluPerspective(m_fov, aspect, 0.1, 100.0);

    glMatrixMode(GL_MODELVIEW);
    glLoadIdentity();

    const float safeZs = std::max(zs, 1.0f);
    const float zoomScale = safeZs / 256.0f;

    // Match SINGLE_PARTICLE CAD default framing to CameraProcessor camDist.
    const float spCadBaseDistance = 1.25f;

    glTranslatef(0.0f, 0.0f, -spCadBaseDistance * zoomScale);

    glRotatef(
        phiRad * 180.0f / static_cast<float>(M_PI),
        1.0f,
        0.0f,
        0.0f
    );

    glRotatef(
        thetaRad * 180.0f / static_cast<float>(M_PI),
        0.0f,
        1.0f,
        0.0f
    );

    glEnable(GL_DEPTH_TEST);
    glDisable(GL_TEXTURE_2D);
    glUseProgram(0);

    drawWorkspaceBoundary();
    drawWorkspaceMajorGrid();

    if (showWorkplane) {
        drawXYWorkplane(
            workplaneSlice,
            hoverValid,
            hoverX,
            hoverY
        );
    }

    drawAxes();
    const ParticleProxy3D& p = m_psystem->getActiveParticle();

    const bool particleVisible =
        !showWorkplane || particleIntersectsSlice(p, workplaneSlice);

    const float4 c = m_psystem->getUniformParticleColor();

    float pos[4] = {
        p.position.x,
        p.position.y,
        p.position.z,
        1.0f
    };

    float color[4] = {
        c.x,
        c.y,
        c.z,
        c.w
    };

    const float rad = p.radius;

    if (particleVisible) {
        if (useMeshRender && hasParticleMeshOBJ()) {
            drawParticleMeshOBJ(
                p,
                c,
                selected,
                fillMeshBounds,
                wireframe
            );
        }
        else if (wireframe) {
            const float4 wireColor = selected
                ? make_float4(1.0f, 0.55f, 0.06f, 1.0f)
                : c;

            drawParticleWireSphere(
                p,
                wireColor,
                selected ? 1.8f : 1.35f,
                1.0f,
                false
            );
        }
        else {
            // Normal shaded sphere pass.
            drawParticleSphere(
                m_program0,
                pos,
                rad,
                color,
                false,
                m_globalLightDir
            );

            // Highlight / selected emissive pass.
            if (selected) {
                float highlightColor[4] = {
                    1.0f,
                    0.35f,
                    0.05f,
                    0.85f
                };

                drawParticleSphere(
                    m_program1,
                    pos,
                    rad * 1.35f,
                    highlightColor,
                    true,
                    m_globalLightDir
                );
            }
        }

        // The only operational collision proxy in this sprint is the
        // particle sphere. Reserved proxy selections never alter this pass.
        if (showCollisionProxy) {
            drawParticleWireSphere(
                p,
                make_float4(0.15f, 0.95f, 1.0f, 1.0f),
                2.25f,
                0.92f,
                true
            );
        }

        if (showRenderCage) {
            drawParticleRenderCage(p);
        }

        // Each attachment is a separate render resource; the particle still has one collision sphere.
        for (size_t i = 0; attachments && i < attachmentCount; ++i) {
            const auto& attachment = attachments[i];
            const auto* mesh = attachment.mesh;
            if (!mesh || mesh->maxExtent <= 0.0f || p.radius <= 0.0f) continue;
            const vec3 center(p.position.x + attachment.jointOffset.x + attachment.meshOffset.x,
                p.position.y + attachment.jointOffset.y + attachment.meshOffset.y,
                p.position.z + attachment.jointOffset.z + attachment.meshOffset.z);
            // Match the base renderer's DEFAULT import fit, then apply authored uniform scale.
            const float scale = std::min(1.0f, 2.0f * p.radius / mesh->maxExtent) * attachment.scale;
            glPushMatrix();
            glTranslatef(center.x, center.y, center.z);
            // Intrinsic authoring convention matches rotateLocalVectorXYZ: pitch, yaw, roll.
			glRotatef(attachment.jointRotationDeg.z, 0, 0, 1);
			glRotatef(attachment.jointRotationDeg.y, 0, 1, 0);
			glRotatef(attachment.jointRotationDeg.x, 1, 0, 0);
            glRotatef(attachment.rotationDeg.z, 0, 0, 1);
            glRotatef(attachment.rotationDeg.y, 0, 1, 0);
            glRotatef(attachment.rotationDeg.x, 1, 0, 0);
            drawMesh(*mesh, vec3(0.0f), scale, mesh->center, make_float4(1, 1, 1, 1), false, wireframe);
            glPopMatrix();
        }

        if (jointOffset) {
            // This is a particle-local editing guide, not an additional collider.
            // The existing model-view/projection matrices track the orbit camera.
            const float3 joint = make_float3(p.position.x + jointOffset->x,
                p.position.y + jointOffset->y, p.position.z + jointOffset->z);
            glUseProgram(0);
            glPushAttrib(GL_ENABLE_BIT | GL_DEPTH_BUFFER_BIT | GL_CURRENT_BIT |
                GL_LINE_BIT | GL_POINT_BIT);
            glDisable(GL_DEPTH_TEST); // keep the pivot visible even inside the sphere
            glDepthMask(GL_FALSE);
            glDisable(GL_BLEND);
            glDisable(GL_LIGHTING);
            glDisable(GL_TEXTURE_2D);
            glDisable(GL_POINT_SMOOTH);
            glDisable(GL_POINT_SPRITE_ARB);
            glDisable(GL_VERTEX_PROGRAM_POINT_SIZE_NV);
            glColor3f(1.0f, 1.0f, 0.0f);
            glLineWidth(1.5f);
            glBegin(GL_LINES);
            glVertex3f(p.position.x, p.position.y, p.position.z);
            glVertex3f(joint.x, joint.y, joint.z);
            glEnd();
            glPointSize(5.0f);
            glBegin(GL_POINTS);
            glVertex3f(joint.x, joint.y, joint.z);
            glEnd();
            if (meshOffset) {
                const float3 center = make_float3(joint.x + meshOffset->x,
                    joint.y + meshOffset->y, joint.z + meshOffset->z);
                glColor3f(0.0f, 1.0f, 0.0f);
                glBegin(GL_LINES);
                glVertex3f(joint.x, joint.y, joint.z);
                glVertex3f(center.x, center.y, center.z);
                glEnd();
                // When offsets are zero the smaller green dot shows inside the yellow pivot.
                glPointSize(3.0f);
                glBegin(GL_POINTS);
                glVertex3f(center.x, center.y, center.z);
                glEnd();
            }
            glPopAttrib();
        }
        if (emitters && emitterCount) {
            glUseProgram(0);
            glPushAttrib(GL_ENABLE_BIT | GL_DEPTH_BUFFER_BIT | GL_CURRENT_BIT | GL_LINE_BIT | GL_POINT_BIT);
            glDisable(GL_DEPTH_TEST);
            glDepthMask(GL_FALSE);
            glDisable(GL_TEXTURE_2D);
            glDisable(GL_LIGHTING);
            glDisable(GL_BLEND);
            glDisable(GL_POINT_SMOOTH);
            glDisable(GL_POINT_SPRITE_ARB);
            glDisable(GL_VERTEX_PROGRAM_POINT_SIZE_NV);
            const float length = (std::max)(0.015f, p.radius * 0.55f);
            // Selected guide drawn last for coincident emitters.
            for (int pass = 0; pass < 2; ++pass) {
                for (size_t i = 0; i < emitterCount; ++i) {
                    const auto& e = emitters[i];
                    if (e.selected != (pass == 1)) continue;
                    const vec3 start(p.position.x + e.positionOffset.x,
                        p.position.y + e.positionOffset.y, p.position.z + e.positionOffset.z);
                    const vec3 dir(e.direction.x, e.direction.y, e.direction.z);
                    const vec3 end = start + dir * length;
                    const vec3 side = glm::normalize(glm::cross(dir,
                        std::abs(dir.y) > 0.9f ? vec3(1, 0, 0) : vec3(0, 1, 0)));
                    const vec3 arm = end - dir * (length * 0.22f);
                    const vec3 a = arm + side * (length * 0.12f);
                    const vec3 b = arm - side * (length * 0.12f);
                    glColor3f(e.color.x, e.color.y, e.color.z);
                    glLineWidth(e.selected ? 2.5f : 1.4f);
                    glBegin(GL_LINES);
                    glVertex3fv(&start.x); glVertex3fv(&end.x);
                    glVertex3fv(&end.x); glVertex3fv(&a.x);
                    glVertex3fv(&end.x); glVertex3fv(&b.x);
                    glEnd();
                    glPointSize(e.selected ? 7.0f : 4.0f);
                    glBegin(GL_POINTS);
                    glVertex3fv(&start.x);
                    glEnd();
                }
            }
            glPopAttrib();
        }
    }
    glUseProgram(0);
}

void EuclidRenderer::displayTextureMapStaticParticlePreview(
    float thetaRad,
    float phiRad,
    float zs,
    float previewRadius,
    bool showCollisionRadius,
    bool showConfigurationGuides,
    bool selectedTarget,
    float revealProgress) {

    m_textureMapPreviewScreenVertices.clear();
    const float reveal = std::max(0.0f,
        std::min(1.0f, revealProgress));
    if (!hasParticleMeshOBJ() ||
        previewRadius <= 0.0f || reveal <= 0.001f) {

        return;
    }

    glViewport(
        0,
        0,
        m_window_w,
        m_window_h
    );

    // ---------------------------------------------------------
    // Match SINGLE_PARTICLE Layer 2 projection.
    // ---------------------------------------------------------
    glMatrixMode(GL_PROJECTION);
    glPushMatrix();
    glLoadIdentity();

    const float aspect =
        m_window_h > 0
        ? static_cast<float>(m_window_w) /
        static_cast<float>(m_window_h)
        : 1.0f;

    gluPerspective(
        m_fov,
        aspect,
        0.1f,
        100.0f
    );

    // ---------------------------------------------------------
    // Match SINGLE_PARTICLE pocket-camera behavior.
    // ---------------------------------------------------------
    glMatrixMode(GL_MODELVIEW);
    glPushMatrix();
    glLoadIdentity();

    const float safeZs =
        std::max(
            zs,
            1.0f
        );

    const float zoomScale =
        safeZs / 256.0f;

    const float spCadBaseDistance =
        1.25f;

    glTranslatef(
        0.0f,
        0.0f,
        -spCadBaseDistance * zoomScale
    );

    glRotatef(
        phiRad *
        180.0f /
        static_cast<float>(M_PI),
        1.0f,
        0.0f,
        0.0f
    );

    glRotatef(
        thetaRad *
        180.0f /
        static_cast<float>(M_PI),
        0.0f,
        1.0f,
        0.0f
    );

    // Generic reveal used by workspace transitions: the wire cage, axes,
    // and target expand together from the centered origin.
    glScalef(reveal, reveal, reveal);

    glEnable(GL_DEPTH_TEST);

    // Layer 2 retains the existing configuration framing.
    // Layer 3 is intentionally a clean textured-mesh preview.
    glUseProgram(0);
    glDisable(GL_TEXTURE_2D);

    if (showConfigurationGuides) {

        drawWorkspaceBoundary();
        drawAxes();
    }

    // ---------------------------------------------------------
    // Render the canonical StaticParticleAsset at the requested
    // texture-map preview radius.
    // ---------------------------------------------------------
    ParticleProxy3D previewParticle;

    previewParticle.position =
        make_float4(0.0f, 0.0f, 0.0f, 1.0f);

    previewParticle.radius = previewRadius;

    const float4 previewColor =
        make_float4(1.0f, 1.0f, 1.0f, 1.0f);

    // FILL keeps the loaded asset uniformly inside the
    // diameter defined by previewRadius.
    drawParticleMeshOBJ(
        previewParticle,
        previewColor,
        selectedTarget,
        true,
        false
    );

    // Cache the actual projected mesh triangles for the Layer 3
    // reference-selection gate. Picking follows the rendered target rather
    // than a hard-coded screen rectangle.
    if (m_particleMesh.maxExtent > 0.0f &&
        (m_particleMesh.vertices.size() % 3u) == 0u) {
        GLdouble modelView[16]{};
        GLdouble projection[16]{};
        GLint viewport[4]{};
        glGetDoublev(GL_MODELVIEW_MATRIX, modelView);
        glGetDoublev(GL_PROJECTION_MATRIX, projection);
        glGetIntegerv(GL_VIEWPORT, viewport);
        const double scale = static_cast<double>(2.0f * previewRadius /
            m_particleMesh.maxExtent);
        m_textureMapPreviewScreenVertices.reserve(m_particleMesh.vertices.size());
        for (const vec3& vertex : m_particleMesh.vertices) {
            const double localX = static_cast<double>(
                vertex.x - m_particleMesh.center.x) * scale;
            const double localY = static_cast<double>(
                vertex.y - m_particleMesh.center.y) * scale;
            const double localZ = static_cast<double>(
                vertex.z - m_particleMesh.center.z) * scale;
            GLdouble windowX = 0.0;
            GLdouble windowY = 0.0;
            GLdouble windowZ = 0.0;
            if (gluProject(localX, localY, localZ,
                modelView, projection, viewport,
                &windowX, &windowY, &windowZ) == GL_TRUE) {
                m_textureMapPreviewScreenVertices.emplace_back(
                    static_cast<float>(windowX),
                    static_cast<float>(m_window_h) -
                        static_cast<float>(windowY));
            }
            else {
                m_textureMapPreviewScreenVertices.clear();
                break;
            }
        }
    }

    glUseProgram(0);

    if (showCollisionRadius) {

        drawParticleWireSphere(
            previewParticle,
            make_float4(0.15f, 0.95f, 1.0f, 1.0f),
            2.25f,
            0.92f,
            true
        );
    }

    // ---------------------------------------------------------
    // Restore matrices.
    // ---------------------------------------------------------
    glMatrixMode(GL_MODELVIEW);
    glPopMatrix();

    glMatrixMode(GL_PROJECTION);
    glPopMatrix();

    glMatrixMode(GL_MODELVIEW);
}

bool EuclidRenderer::hitTestTextureMapPreview(int x, int y) const {
    const vec2 point(static_cast<float>(x), static_cast<float>(y));

    auto edge = [](const vec2& a, const vec2& b, const vec2& p) {
        return 
            (p.x - a.x) * 
            (b.y - a.y) - (p.y - a.y) * 
            (b.x - a.x);
    };

    for (size_t i = 0u; i + 2u < m_textureMapPreviewScreenVertices.size(); i += 3u) {

        const vec2& a = m_textureMapPreviewScreenVertices[i];
        const vec2& b = m_textureMapPreviewScreenVertices[i + 1u];
        const vec2& c = m_textureMapPreviewScreenVertices[i + 2u];

        const float ab = edge(a, b, point);
        const float bc = edge(b, c, point);
        const float ca = edge(c, a, point);

        const bool negative = ab < 0.0f || bc < 0.0f || ca < 0.0f;
        const bool positive = ab > 0.0f || bc > 0.0f || ca > 0.0f;

        if (!(negative && positive)) return true;
    }
    return false;
}

void EuclidRenderer::displayTextureMapPixelEditor(
    const vitru::ImageRGBA8& atlasImage,
    uint32_t faceIndex,
    uint32_t gridDivisions,
    int cursorX,
    int cursorY,
    const vector<vitru::Vec2>& contourPoints,
    bool contourClosed,
    float editorZoom,
    float transitionVisibility) {

    if (!atlasImage.valid() || faceIndex >= 6u || gridDivisions == 0u)
        return;

    const float visibility = std::max(0.0f,
        std::min(1.0f, transitionVisibility));
    if (visibility <= 0.001f) return;

    const float canvas = std::min(
        static_cast<float>(m_window_h) * 0.72f,
        static_cast<float>(m_window_w) * 0.55f) *
		std::max(0.65f, std::min(1.65f, editorZoom)) * visibility;
    const float centerX = static_cast<float>(m_window_w) *
        (0.50f + 0.12f * visibility);
    const float left = centerX - canvas * 0.5f;
    const float bottom = (static_cast<float>(m_window_h) - canvas) * 0.5f;
    const float right = left + canvas;
    const float top = bottom + canvas;
    const float u0 = static_cast<float>(faceIndex % 3u) / 3.0f;
    const float u1 = static_cast<float>(faceIndex % 3u + 1u) / 3.0f;
    const float v0 = static_cast<float>(faceIndex / 3u) / 2.0f;
    const float v1 = static_cast<float>(faceIndex / 3u + 1u) / 2.0f;

    GLint oldProgram = 0;
    glGetIntegerv(GL_CURRENT_PROGRAM, &oldProgram);
    glUseProgram(0);
    glPushAttrib(GL_ENABLE_BIT | GL_COLOR_BUFFER_BIT | GL_LINE_BIT |
        GL_POINT_BIT | GL_TEXTURE_BIT | GL_DEPTH_BUFFER_BIT);
    glDisable(GL_DEPTH_TEST);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);

    glMatrixMode(GL_PROJECTION);
    glPushMatrix();
    glLoadIdentity();
    glOrtho(0.0, static_cast<double>(m_window_w), 0.0,
        static_cast<double>(m_window_h), -1.0, 1.0);
    glMatrixMode(GL_MODELVIEW);
    glPushMatrix();
    glLoadIdentity();

    GLuint texture = 0;
    glGenTextures(1, &texture);
    glBindTexture(GL_TEXTURE_2D, texture);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8,
        static_cast<GLsizei>(atlasImage.width),
        static_cast<GLsizei>(atlasImage.height), 0,
        GL_RGBA, GL_UNSIGNED_BYTE, atlasImage.pixels.data());
    glEnable(GL_TEXTURE_2D);
    glColor4f(1.0f, 1.0f, 1.0f, visibility);
    glBegin(GL_QUADS);
    glTexCoord2f(u0, v0); glVertex2f(left, bottom);
    glTexCoord2f(u1, v0); glVertex2f(right, bottom);
    glTexCoord2f(u1, v1); glVertex2f(right, top);
    glTexCoord2f(u0, v1); glVertex2f(left, top);
    glEnd();
    glDisable(GL_TEXTURE_2D);
    glBindTexture(GL_TEXTURE_2D, 0);
    glDeleteTextures(1, &texture);

    // Faint selected-face UV geometry derived from the currently loaded
    // StaticParticle mesh. This is an editor-only guide and never touches
    // the CPU texture buffer or saved output.
    if (m_particleMesh.uvs.size() == m_particleMesh.vertices.size() &&
        (m_particleMesh.uvs.size() % 3u) == 0u) {

        auto drawUvGeometry = [&](float width, float r, float g,
            float b, float alpha) {

            glLineWidth(width);
            glColor4f(r, g, b, alpha);
            glBegin(GL_LINES);

            for (size_t i = 0u; i + 2u < m_particleMesh.uvs.size(); i += 3u) {

                const vec2 centroid =
                    (m_particleMesh.uvs[i] + m_particleMesh.uvs[i + 1u] +
                        m_particleMesh.uvs[i + 2u]) / 3.0f;

                const int triangleColumn = (std::min)(2,(std::max)(0, static_cast<int>(floor(centroid.x * 3.0f))));
                const int triangleRow = (std::min)(1,(std::max)(0, static_cast<int>(floor(centroid.y * 2.0f))));
                
                if (triangleColumn != static_cast<int>(faceIndex % 3u) ||
                    triangleRow != static_cast<int>(faceIndex / 3u)) continue;

                for (int edgeIndex = 0; edgeIndex < 3; edgeIndex++) {
                    const vec2& a = m_particleMesh.uvs[i + static_cast<size_t>(edgeIndex)];
                    const vec2& bPoint = m_particleMesh.uvs[i + static_cast<size_t>((edgeIndex + 1) % 3)];
                    const float ax = (a.x - u0) / (u1 - u0);
                    const float ay = (a.y - v0) / (v1 - v0);
                    const float bx = (bPoint.x - u0) / (u1 - u0);
                    const float by = (bPoint.y - v0) / (v1 - v0);
                    glVertex2f(left + ax * canvas, bottom + ay * canvas);
                    glVertex2f(left + bx * canvas, bottom + by * canvas);
                }
            }
            glEnd();
        };
        drawUvGeometry(2.4f, 0.0f, 0.0f, 0.0f,
            0.28f * visibility);
        drawUvGeometry(1.0f, 0.82f, 0.96f, 1.0f,
            0.45f * visibility);
    }

    glLineWidth(1.0f);
    glBegin(GL_LINES);
    for (uint32_t i = 0u; i <= gridDivisions; i++) {
        const float t = static_cast<float>(i) /
            static_cast<float>(gridDivisions);
        if ((i % 8u) == 0u)
            glColor4f(0.2f, 1.0f, 0.9f, 0.55f * visibility);
        else glColor4f(0.0f, 0.0f, 0.0f, 0.28f * visibility);
        glVertex2f(left + canvas * t, bottom);
        glVertex2f(left + canvas * t, top);
        glVertex2f(left, bottom + canvas * t);
        glVertex2f(right, bottom + canvas * t);
    }
    glEnd();

    if (cursorX >= 0 && cursorY >= 0 &&
        cursorX < static_cast<int>(gridDivisions) &&
        cursorY < static_cast<int>(gridDivisions)) {
        const float cell = canvas / static_cast<float>(gridDivisions);
        const float x0 = left + static_cast<float>(cursorX) * cell;
        const float y0 = bottom + static_cast<float>(cursorY) * cell;
        glLineWidth(2.5f);
        glColor4f(1.0f, 0.85f, 0.05f, visibility);
        glBegin(GL_LINE_LOOP);
        glVertex2f(x0, y0); glVertex2f(x0 + cell, y0);
        glVertex2f(x0 + cell, y0 + cell); glVertex2f(x0, y0 + cell);
        glEnd();
    }

    if (contourPoints.size() >= 2u) {
        auto drawContour = [&](float width, float r, float g, float b) {
            glLineWidth(width);
            glColor4f(r, g, b, visibility);
            glBegin(contourClosed ? GL_LINE_LOOP : GL_LINE_STRIP);
            for (const vitru::Vec2& point : contourPoints)
                glVertex2f(left + point.x * canvas, bottom + point.y * canvas);
            glEnd();
        };
        drawContour(5.0f, 0.0f, 0.0f, 0.0f);
        drawContour(2.5f, 0.0f, 0.95f, 1.0f);

        glPointSize(10.0f);
        glBegin(GL_POINTS);
        for (size_t i = 0; i < contourPoints.size(); i++) {
            if (i == 0u)
                glColor4f(0.1f, 1.0f, 0.25f, visibility);
            else if (i + 1u == contourPoints.size())
                glColor4f(1.0f, 0.45f, 0.05f, visibility);
            else glColor4f(0.0f, 0.95f, 1.0f, visibility);
            glVertex2f(left + contourPoints[i].x * canvas,
                bottom + contourPoints[i].y * canvas);
        }
        glEnd();
    }

    glMatrixMode(GL_MODELVIEW);
    glPopMatrix();
    glMatrixMode(GL_PROJECTION);
    glPopMatrix();
    glMatrixMode(GL_MODELVIEW);
    glPopAttrib();
    glUseProgram(static_cast<GLuint>(oldProgram));
}

void EuclidRenderer::displayParticleMeshVolumeWorkspace(
    float thetaRad,
    float phiRad,
    float zs,
    int volumeDim,
    bool selected,
    bool wireframe) {

    if (!m_psystem ||
        !hasParticleMeshOBJ() ||
        volumeDim <= 0) {

        return;
    }

    GLint previousMatrixMode = GL_MODELVIEW;
    glGetIntegerv(
        GL_MATRIX_MODE,
        &previousMatrixMode
    );

    glPushAttrib(GL_ALL_ATTRIB_BITS);

    glViewport(
        0,
        0,
        m_window_w,
        m_window_h
    );

    // ---------------------------------------------------------
    // Use the same projection family as the volume overlays and
    // Marching-Cubes workspace.
    // ---------------------------------------------------------
    glMatrixMode(GL_PROJECTION);
    glPushMatrix();
    glLoadIdentity();

    const float aspect =
        m_window_h > 0
        ? static_cast<float>(m_window_w) /
        static_cast<float>(m_window_h)
        : 1.0f;

    gluPerspective(
        m_fov,
        aspect,
        1.0f,
        2000.0f
    );

    glMatrixMode(GL_MODELVIEW);
    glPushMatrix();
    glLoadIdentity();

    // Match the volumetric editor and its orientation guides.
    glTranslatef(
        0.0f,
        0.0f,
        -zs
    );

    glRotatef(
        phiRad *
        180.0f /
        static_cast<float>(M_PI),
        1.0f,
        0.0f,
        0.0f
    );

    glRotatef(
        thetaRad *
        180.0f /
        static_cast<float>(M_PI),
        0.0f,
        1.0f,
        0.0f
    );

    glEnable(GL_DEPTH_TEST);
    glDepthMask(GL_TRUE);
    glDisable(GL_CULL_FACE);

    // ---------------------------------------------------------
    // Construct a temporary preview anchor in volume units.
    //
    // The normal particle workspace uses a tiny particle radius.
    // The volume workspace instead spans approximately:
    //
    //     -volumeDim / 2 ... +volumeDim / 2
    //
    // A radius of 0.46 * volumeDim keeps the mesh slightly inside
    // the permanent volume cage.
    // ---------------------------------------------------------
    ParticleProxy3D previewParticle =
        m_psystem->getActiveParticle();

    previewParticle.position.x = 0.0f;
    previewParticle.position.y = 0.0f;
    previewParticle.position.z = 0.0f;

    previewParticle.radius =
        0.46f *
        static_cast<float>(volumeDim);

    const float4 meshColor =
        m_psystem->getUniformParticleColor();

    // FILL is intentionally true here so the loaded BASE is
    // normalized into the volumetric authoring cage.
    drawParticleMeshOBJ(
        previewParticle,
        meshColor,
        selected,
        true,
        wireframe
    );

    // ---------------------------------------------------------
    // Draw the fixed volumetric domain cage around the mesh.
    // ---------------------------------------------------------
    glUseProgram(0);
    glDisable(GL_TEXTURE_2D);
    glDisable(GL_LIGHTING);

    glEnable(GL_BLEND);
    glBlendFunc(
        GL_SRC_ALPHA,
        GL_ONE_MINUS_SRC_ALPHA
    );

    glDepthMask(GL_FALSE);

    const int majorEvery =
        std::max(
            1,
            volumeDim / 16
        );

    drawVolumeBoundaryCage(
        volumeDim,
        majorEvery,
        1.0f
    );

    glDepthMask(GL_TRUE);
    glDisable(GL_BLEND);

    // ---------------------------------------------------------
    // Restore matrices and OpenGL state.
    // ---------------------------------------------------------
    glMatrixMode(GL_MODELVIEW);
    glPopMatrix();

    glMatrixMode(GL_PROJECTION);
    glPopMatrix();

    glMatrixMode(
        static_cast<GLenum>(previousMatrixMode)
    );

    glPopAttrib();
}

void EuclidRenderer::drawVolumeOffsetGridPlane(
    int volumeDim,
    VolumeOffsetAxis offsetAxis,
    float normalizedIncrement) {

    if (volumeDim <= 0 || normalizedIncrement <= 0.0f) return;

    const float halfExtent =
        0.5f * static_cast<float>(volumeDim);

    // Offset increments are expressed in normalized volume units.
    //
    // For a 128^3 field:
    //
    //     normalized 1.00 = 64 voxel units
    //     normalized 0.01 = 0.64 voxel units
    const float minorStep =
        normalizedIncrement * halfExtent;

    if (minorStep <= 0.0f) {
        return;
    }

    const int halfStepCount =
        std::max(1, static_cast<int>(floorf(halfExtent / minorStep)));

    // With increment 0.01:
    //
    //     minor line every 0.01
    //     major line every 0.10
    const int majorEvery =
        getOffsetGridMajorEvery(normalizedIncrement);

    const bool drawXZ =
        offsetAxis == VOLUME_OFFSET_AXIS_Z;

    glLineWidth(1.0f);
    glBegin(GL_LINES);

    for (int i = -halfStepCount; i <= halfStepCount; i++) {

        const float position =
            static_cast<float>(i) * minorStep;

        if (position < -halfExtent || position > halfExtent)
            continue;

        const bool major = (i % majorEvery) == 0;

        if (major) {
            glColor4f(0.32f, 1.00f, 0.82f, 0.34f);
        }
        else {
            glColor4f(0.18f, 0.82f, 0.72f, 0.11f);
        }

        if (drawXZ) {
            // X-parallel line at Z = position.
            glVertex3f(-halfExtent, 0.0f, position);
            glVertex3f(halfExtent, 0.0f, position);

            // Z-parallel line at X = position.
            glVertex3f(position, 0.0f, -halfExtent);
            glVertex3f(position, 0.0f, halfExtent);
        }
        else {
            // X-parallel line at Y = position.
            glVertex3f(-halfExtent, position, 0.0f);
            glVertex3f(halfExtent, position, 0.0f);

            // Y-parallel line at X = position.
            glVertex3f(position, -halfExtent, 0.0f);
            glVertex3f(position, halfExtent, 0.0f);
        }
    }

    glEnd();

    // ---------------------------------------------------------
    // Plane boundary.
    // ---------------------------------------------------------
    glLineWidth(1.8f);
    glColor4f(0.42f, 1.00f, 0.86f, 0.72f);

    glBegin(GL_LINE_LOOP);
    if (drawXZ) {
        glVertex3f(-halfExtent, 0.0f, -halfExtent);
        glVertex3f(halfExtent, 0.0f, -halfExtent);
        glVertex3f(halfExtent, 0.0f, halfExtent);
        glVertex3f(-halfExtent, 0.0f, halfExtent);
    }
    else {
        glVertex3f(-halfExtent, -halfExtent, 0.0f);
        glVertex3f(halfExtent, -halfExtent, 0.0f);
        glVertex3f(halfExtent, halfExtent, 0.0f);
        glVertex3f(-halfExtent, halfExtent, 0.0f);
    }

    glEnd();

    // ---------------------------------------------------------
    // Highlight the currently selected offset vector.
    // ---------------------------------------------------------
    glLineWidth(3.5f);
    glBegin(GL_LINES);

    switch (offsetAxis) {
    case VOLUME_OFFSET_AXIS_Y:
        // Y vector: dark green.
        glColor4f(0.0f, 0.58f, 0.18f, 0.95f);

        glVertex3f(0.0f, -halfExtent, 0.0f);
        glVertex3f(0.0f, halfExtent, 0.0f);
        break;

    case VOLUME_OFFSET_AXIS_Z:
        // Z vector: cyan.
        glColor4f(0.0f, 1.0f, 1.0f, 0.95f);

        glVertex3f(0.0f, 0.0f, -halfExtent);
        glVertex3f(0.0f, 0.0f, halfExtent);
        break;

    default:
    case VOLUME_OFFSET_AXIS_X:
        // X vector: pink.
        glColor4f(1.0f, 0.25f, 0.65f, 0.95f);

        glVertex3f(-halfExtent, 0.0f, 0.0f);
        glVertex3f(halfExtent, 0.0f, 0.0f);
        break;
    }

    glEnd();
    glLineWidth(1.0f);
}

void EuclidRenderer::displayXYWorkplane(
    int slice,
    bool hoverValid,
    float hoverX,
    float hoverY,
    bool selected) {

    const float s = 2.0f;
    const int sliceRange = 64;

    const float z =
        (static_cast<float>(slice) / static_cast<float>(sliceRange)) * s;

    glUseProgram(0);
    glDisable(GL_TEXTURE_2D);

    glEnable(GL_DEPTH_TEST);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);

    // Do not let the scanner plane occlude particle/axes.
    glDepthMask(GL_FALSE);

    // Workplane border.
    glLineWidth(2.0f);
    glColor4f(0.82f, 0.90f, 1.0f, 0.75f);

    glBegin(GL_LINE_LOOP);
    glVertex3f(-s, -s, z);
    glVertex3f(s, -s, z);
    glVertex3f(s, s, z);
    glVertex3f(-s, s, z);
    glEnd();

    // Workplane grid.
    const int divisions = 16;

    glLineWidth(1.0f);
    glBegin(GL_LINES);

    for (int i = -divisions; i <= divisions; ++i) {
        const float t =
            static_cast<float>(i) / static_cast<float>(divisions);

        const float x = t * s;
        const float y = t * s;

        if ((i % 4) == 0) {
            glColor4f(0.75f, 0.85f, 1.0f, 0.45f);
        }
        else {
            glColor4f(0.55f, 0.65f, 0.90f, 0.20f);
        }

        glVertex3f(x, -s, z);
        glVertex3f(x, s, z);

        glVertex3f(-s, y, z);
        glVertex3f(s, y, z);
    }

    glEnd();

    // Center cross.
    glLineWidth(1.5f);
    glColor4f(0.90f, 0.95f, 1.0f, 0.55f);

    glBegin(GL_LINES);
    glVertex3f(-s, 0.0f, z);
    glVertex3f(s, 0.0f, z);

    glVertex3f(0.0f, -s, z);
    glVertex3f(0.0f, s, z);
    glEnd();

    // Hover crosshair.
    if (hoverValid) {
        const float h = selected ? 0.12f : 0.08f;

        glLineWidth(selected ? 3.0f : 2.0f);

        if (selected) {
            glColor4f(1.0f, 0.45f, 0.05f, 0.95f);
        }
        else {
            glColor4f(1.0f, 1.0f, 0.15f, 0.95f);
        }

        glBegin(GL_LINES);
        glVertex3f(hoverX - h, hoverY, z + 0.01f);
        glVertex3f(hoverX + h, hoverY, z + 0.01f);

        glVertex3f(hoverX, hoverY - h, z + 0.01f);
        glVertex3f(hoverX, hoverY + h, z + 0.01f);
        glEnd();
    }

    glDepthMask(GL_TRUE);
    glDisable(GL_BLEND);
    glLineWidth(1.0f);
}

void EuclidRenderer::displayMarchingCubesVoxelGrid(
    float thetaRad,
    float phiRad,
    float zs,
    int volumeDim,
    int majorEvery,
    float halfExtent) {

    glViewport(0, 0, m_window_w, m_window_h);

    glMatrixMode(GL_PROJECTION);
    glPushMatrix();
    glLoadIdentity();

    const float aspect = (m_window_h > 0)
        ? static_cast<float>(m_window_w) / static_cast<float>(m_window_h)
        : 1.0f;

    // Match MarchingCubes::renderWireframe().
    gluPerspective(m_fov, aspect, 1.0, 2000.0);

    glMatrixMode(GL_MODELVIEW);
    glPushMatrix();
    glLoadIdentity();

    // Match MarchingCubes::renderWireframe().
    // This makes the MC volume box zoom together with the generated mesh.
    glTranslatef(0.0f, 0.0f, -zs);

    glRotatef(
        phiRad * 180.0f / static_cast<float>(M_PI),
        1.0f,
        0.0f,
        0.0f
    );

    glRotatef(
        thetaRad * 180.0f / static_cast<float>(M_PI),
        0.0f,
        1.0f,
        0.0f
    );

    glUseProgram(0);
    glDisable(GL_TEXTURE_2D);
    glDisable(GL_LIGHTING);

    // The CUDA raycast is screen-space, so keep this as overlay geometry.
    glDisable(GL_DEPTH_TEST);
    glDepthMask(GL_FALSE);

    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);

    drawMarchingCubesVoxelGridWire(
        volumeDim,
        majorEvery,
        halfExtent
    );

    glDisable(GL_BLEND);
    glDepthMask(GL_TRUE);
    glEnable(GL_DEPTH_TEST);

    glMatrixMode(GL_MODELVIEW);
    glPopMatrix();

    glMatrixMode(GL_PROJECTION);
    glPopMatrix();

    glMatrixMode(GL_MODELVIEW);
}

void EuclidRenderer::displayActiveVoxelWireFrame(
    float thetaRad,
    float phiRad,
    float zs,
    const vector<uint>& activeVoxelIds,
    int gridX, int gridY, int gridZ,
    int maxBoxes,
    float alpha) {

    if (activeVoxelIds.empty()) return;
    if (gridX <= 0 || gridY <= 0 || gridZ <= 0) return;

    glViewport(0, 0, m_window_w, m_window_h);

    glMatrixMode(GL_PROJECTION);
    glPushMatrix();
    glLoadIdentity();

    const float aspect = (m_window_h > 0)
        ? static_cast<float>(m_window_w) / static_cast<float>(m_window_h)
        : 1.0f;

    gluPerspective(m_fov, aspect, 1.0, 2000.0);
    glMatrixMode(GL_MODELVIEW);
    glPushMatrix();
    glLoadIdentity();

    glTranslatef(0.0f, 0.0f, -zs);
    glRotatef(
        phiRad * 180.0f / static_cast<float>(M_PI),
        1.0f, 0.0f, 0.0f
    );

    glRotatef(
        thetaRad * 180.0f / static_cast<float>(M_PI),
        0.0f, 1.0f, 0.0f
    );

    glUseProgram(0);
    glDisable(GL_TEXTURE_2D);
    glDisable(GL_LIGHTING);

    // this debug overlay over the CUDA raycast texture
    glDisable(GL_DEPTH_TEST);
    glDepthMask(GL_FALSE);

    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);

    glLineWidth(1.1f);
    glColor4f(1.0f, 0.82f, 0.22f, alpha);

    const int count = static_cast<int>(activeVoxelIds.size());
    const int stride =
        (count > maxBoxes && maxBoxes > 0)
        ? std::max(1, count / maxBoxes)
        : 1;

    for (int n = 0; n < count; n += stride) {
        drawActiveVoxelCellWire(
            activeVoxelIds[n],
            gridX, gridY, gridZ
        );
    }

    glLineWidth(1.0f);

    glDisable(GL_BLEND);
    glDepthMask(GL_TRUE);
    glEnable(GL_DEPTH_TEST);

    glMatrixMode(GL_MODELVIEW);
    glPopMatrix();

    glMatrixMode(GL_PROJECTION);
    glPopMatrix();

    glMatrixMode(GL_MODELVIEW);
}

void EuclidRenderer::displayMarchingCubesTriangleWireFrame(
    float thetaRad,
    float phiRad,
    float zs,
    const vector<float4>& verts,
    float alpha,
    int maxTriangles) {

    if (verts.empty()) return;

    glViewport(0, 0, m_window_w, m_window_h);

    glMatrixMode(GL_PROJECTION);
    glPushMatrix();
    glLoadIdentity();

    const float aspect = (m_window_h > 0)
        ? static_cast<float>(m_window_w) / static_cast<float>(m_window_h)
        : 1.0f;

    gluPerspective(m_fov, aspect, 1.0, 2000.0);

    glMatrixMode(GL_MODELVIEW);
    glPushMatrix();
    glLoadIdentity();

    // Use the same volume-space camera convention as the rest of the OpenGL overlays.
    glTranslatef(0.0f, 0.0f, -zs);
    glRotatef(phiRad * 180.0f / static_cast<float>(M_PI), 1.0f, 0.0f, 0.0f);
    glRotatef(thetaRad * 180.0f / static_cast<float>(M_PI), 0.0f, 1.0f, 0.0f);

    glPushAttrib(
        GL_ENABLE_BIT |
        GL_LINE_BIT |
        GL_POLYGON_BIT |
        GL_DEPTH_BUFFER_BIT |
        GL_COLOR_BUFFER_BIT |
        GL_CURRENT_BIT
    );

    GLint oldProgram = 0;
    glGetIntegerv(GL_CURRENT_PROGRAM, &oldProgram);

    glUseProgram(0);
    glDisable(GL_TEXTURE_2D);
    glDisable(GL_LIGHTING);

    glEnable(GL_DEPTH_TEST);
    glDepthMask(GL_TRUE);

    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);

    //glPolygonMode(GL_FRONT_AND_BACK, GL_LINE);
    glLineWidth(1.15f);
    glColor4f(1.0f, 0.96f, 0.92f, alpha);

    const int totalVerts = static_cast<int>(verts.size());
    const int totalTriangles = totalVerts / 3;
    const int drawTriangles = std::min(totalTriangles, maxTriangles);
    const int drawVerts = drawTriangles * 3;

    glBegin(GL_TRIANGLES);
    for (int i = 0; i < drawVerts; i++) {
        glVertex3f(verts[i].x, verts[i].y, verts[i].z);
    }
    glEnd();

    glPolygonMode(GL_FRONT_AND_BACK, GL_FILL);

    glUseProgram(static_cast<GLuint>(oldProgram));
    glPopAttrib();

    glMatrixMode(GL_MODELVIEW);
    glPopMatrix();

    glMatrixMode(GL_PROJECTION);
    glPopMatrix();

    glMatrixMode(GL_MODELVIEW);
}

void EuclidRenderer::clearParticleMeshOBJ() {
    m_particleMesh.clear();
}

void EuclidRenderer::ParticleMesh::clear() {
    if (vbo) {
        glDeleteBuffers(1, &vbo);
        vbo = 0;
    }

    vertexCount = 0;

    vertices.clear();
    normals.clear();
    uvs.clear();
    ranges.clear();
    materials.clear();

    for (ParticleMeshTexture& texture : textures) {
        if (texture.handle) glDeleteTextures(1, &texture.handle);
        texture.handle = 0;
    }
    textures.clear();
    if (whiteTexture) {
        glDeleteTextures(1, &whiteTexture);
        whiteTexture = 0;
    }

    minimum = vec3(0.0f);
    maximum = vec3(0.0f);
    center = vec3(0.0f);

    maxExtent = 1.0f;
    loaded = false;
    path.clear();
}

bool EuclidRenderer::uploadParticleMeshVBO(ParticleMesh& mesh) {
    mesh.vertexCount = 0;

    if (mesh.vertices.empty()) return false;


    if (mesh.normals.size() !=
        mesh.vertices.size()) {

        printf(
            "[EuclidRenderer] OBJ VBO upload failed: "
            "position/normal count mismatch. "
            "positions=%zu normals=%zu\n",
            mesh.vertices.size(),
            mesh.normals.size()
        );

        return false;
    }

    const bool uvsAvailable =
        mesh.uvs.size() == mesh.vertices.size();

    vector<ParticleMeshVertex> packedVertices;
    packedVertices.resize(mesh.vertices.size());

    for (size_t i = 0; i < mesh.vertices.size(); i++) {

        vec3 normal = mesh.normals[i];
        const float normalLengthSquared = dot(normal, normal);

        if (normalLengthSquared > 1.0e-12f) {
            normal /= sqrtf(normalLengthSquared);
        }
        else {
            normal = vec3(0.0f, 1.0f, 0.0f);
        }

        packedVertices[i].position = mesh.vertices[i];
        packedVertices[i].normal = normal;
        packedVertices[i].texcoord = uvsAvailable
            ? mesh.uvs[i]
            : vec2(0.0f);
    }

    if (!mesh.vbo) {
        glGenBuffers(1, &mesh.vbo);
    }

    if (!mesh.vbo) {
        printf(
            "[EuclidRenderer] OBJ VBO upload failed: "
            "glGenBuffers returned zero.\n"
        );

        return false;
    }

    GLint previousArrayBuffer = 0;

    glGetIntegerv(
        GL_ARRAY_BUFFER_BINDING,
        &previousArrayBuffer
    );

    glBindBuffer(
        GL_ARRAY_BUFFER,
        mesh.vbo
    );

    glBufferData(
        GL_ARRAY_BUFFER,
        packedVertices.size() *
        sizeof(ParticleMeshVertex),
        packedVertices.data(),
        GL_STATIC_DRAW
    );

    GLint bytes = 0;
    glGetBufferParameteriv(GL_ARRAY_BUFFER, GL_BUFFER_SIZE, &bytes);
    glBindBuffer(GL_ARRAY_BUFFER, static_cast<GLuint>(previousArrayBuffer));
    if (bytes <= 0 || static_cast<size_t>(bytes) != packedVertices.size() * sizeof(ParticleMeshVertex))
        return false;

    mesh.vertexCount =
        static_cast<GLsizei>(packedVertices.size());

    printf(
        "[EuclidRenderer] OBJ mesh uploaded: "
        "vbo=%u vertices=%d bytes=%zu\n",
        static_cast<unsigned int>(mesh.vbo),
        static_cast<int>(mesh.vertexCount),
        packedVertices.size() *
        sizeof(ParticleMeshVertex)
    );

    return mesh.vertexCount > 0;
}

void EuclidRenderer::displayVolumeOrientationAxes(
    float thetaRad,
    float phiRad,
    VolumeAxisGuideMode guideMode,
    const VolumeObjectBasis& bakedBasis,
    const VolumeObjectBasis& effectiveBasis,
    float pitchDeg,
    float yawDeg,
    float rollDeg) {

    glMatrixMode(GL_PROJECTION);
    glPushMatrix();
    glLoadIdentity();

    const float aspect = (m_window_h > 0)
        ? static_cast<float>(m_window_w) / static_cast<float>(m_window_h)
        : 1.0f;

    gluPerspective(m_fov, aspect, 0.1, 100.0);

    glMatrixMode(GL_MODELVIEW);
    glPushMatrix();
    glLoadIdentity();

    // Stable overlay size, but same orientation as the volume ray camera.
    glTranslatef(0.0f, 0.0f, -4.0f);

    glRotatef(
        phiRad * 180.0f / static_cast<float>(M_PI),
        1.0f,
        0.0f,
        0.0f
    );

    glRotatef(
        thetaRad * 180.0f / static_cast<float>(M_PI),
        0.0f,
        1.0f,
        0.0f
    );

    glUseProgram(0);
    glDisable(GL_TEXTURE_2D);
    glDisable(GL_DEPTH_TEST);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);

    drawVolumeAxes(
        guideMode,
        bakedBasis,
        effectiveBasis,
        pitchDeg,
        yawDeg,
        rollDeg
    );

    glDisable(GL_BLEND);
    glEnable(GL_DEPTH_TEST);

    glMatrixMode(GL_MODELVIEW);
    glPopMatrix();

    glMatrixMode(GL_PROJECTION);
    glPopMatrix();

    glMatrixMode(GL_MODELVIEW);
}

// The depth plane follows the RGBA plane in the mapped volume PBO. CUDA writes
// bottom-up OpenGL window depth so intersecting parts occlude one another.
void EuclidRenderer::displayVolumeReference(const ParticleMesh& mesh, float theta,
    float phi, float zs, const vec3& offset, const vec3& railEnd, bool showRail) {
    if (!m_pbo || !mesh.loaded || m_window_w <= 0 || m_window_h <= 0) return;
    glPushAttrib(GL_ENABLE_BIT | GL_DEPTH_BUFFER_BIT | GL_CURRENT_BIT |
        GL_LINE_BIT | GL_COLOR_BUFFER_BIT | GL_TRANSFORM_BIT);
    glPushClientAttrib(GL_CLIENT_PIXEL_STORE_BIT);
    glUseProgram(0);
    glDisable(GL_TEXTURE_2D);
    glEnable(GL_DEPTH_TEST);
    glDepthMask(GL_TRUE);
    glDepthFunc(GL_ALWAYS);
    glBindBuffer(GL_PIXEL_UNPACK_BUFFER, m_pbo);
    const size_t depthOffset = static_cast<size_t>(m_window_w) * m_window_h * sizeof(uchar4);
    // GL_DEPTH_COMPONENT still generates fragments with the current raster
    // color. Suppress those writes so the displayed SDF color stays intact.
    glPushAttrib(GL_COLOR_BUFFER_BIT);
    glColorMask(GL_FALSE, GL_FALSE, GL_FALSE, GL_FALSE);
    GLint viewport[4];
    glGetIntegerv(GL_VIEWPORT, viewport);
    glWindowPos2i(viewport[0], viewport[1]);
    glDrawPixels(m_window_w, m_window_h, GL_DEPTH_COMPONENT, GL_FLOAT,
        reinterpret_cast<const void*>(depthOffset));
    glPopAttrib();
    glPopClientAttrib();

    glMatrixMode(GL_PROJECTION);
    glPushMatrix();
    glLoadIdentity();
    gluPerspective(60.0, static_cast<double>(m_window_w) / m_window_h, 1.0, 2000.0);
    glMatrixMode(GL_MODELVIEW);
    glPushMatrix();
    glLoadIdentity();
    glTranslatef(0, 0, -zs);
    glRotatef(glm::degrees(phi), 1, 0, 0);
    glRotatef(glm::degrees(theta), 0, 1, 0);

    // Native VSPA vertices already use the volume's units and authored origin.
    drawMesh(mesh, offset, 1.0f, vec3(0.0f), make_float4(1, 1, 1, 1), false, false);
    if (showRail) {
        glDisable(GL_DEPTH_TEST);
        glColor3f(1.0f, 0.84f, 0.24f);
        glLineWidth(1.5f);
        glBegin(GL_LINES);
        glVertex3f(0, 0, 0);
        glVertex3fv(glm::value_ptr(railEnd));
        glEnd();
        glPushAttrib(GL_POINT_BIT);
        glPointSize(7.0f);
        glBegin(GL_POINTS);
        glVertex3fv(glm::value_ptr(offset));
        glEnd();
        glPopAttrib();
    }
    glPopMatrix();
    glMatrixMode(GL_PROJECTION);
    glPopMatrix();
    glPopAttrib();
}

void EuclidRenderer::displayVolumeInjectionVoxelPreview(
    float thetaRad, float phiRad, float zs,
    int volumeDim, float alphaScale,
    int injectionDx, int injectionDy, int injectionDz) {
    if (volumeDim <= 0) return;

    alphaScale = std::max(0.0f, std::min(1.0f, alphaScale));

    const bool hasInjectionVoxel =
        injectionDx != 0 ||
        injectionDy != 0 ||
        injectionDz != 0;

    // ---------------------------------------------------------
    // Projection matching the existing volume overlays.
    // ---------------------------------------------------------
    glMatrixMode(GL_PROJECTION);
    glPushMatrix();
    glLoadIdentity();

    const float aspect = (m_window_h > 0)
        ? static_cast<float>(m_window_w) / static_cast<float>(m_window_h)
        : 1.0f;

    gluPerspective(m_fov, aspect, 1.0f, 2000.0f);

    // ---------------------------------------------------------
    // Match the CUDA volume camera orientation.
    // ---------------------------------------------------------
    glMatrixMode(GL_MODELVIEW);
    glPushMatrix();
    glLoadIdentity();

    glTranslatef(0.0f, 0.0f, -zs);

    glRotatef(phiRad * 180.0f /
        static_cast<float>(M_PI),
        1.0f, 0.0f, 0.0f);

    glRotatef(thetaRad * 180.0f /
        static_cast<float>(M_PI),
        0.0f, 1.0f, 0.0f);

    // ---------------------------------------------------------
    // Transparent overlay state.
    //
    // The scalar field has already been rendered into the
    // screen-space texture, so this cage is intentionally drawn
    // over it without depth rejection.
    // ---------------------------------------------------------
    glUseProgram(0);
    glDisable(GL_TEXTURE_2D);
    glDisable(GL_LIGHTING);
    glDisable(GL_DEPTH_TEST);
    glDepthMask(GL_FALSE);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);

    const int majorEvery = std::max(1, volumeDim / 16);

    const vec4 cyanMajor(0.24f, 1.00f, 0.78f, 0.16f);
    const vec4 cyanMinor(0.10f, 0.82f, 0.66f, 0.45f);
    const vec4 cyanEdge(0.38f, 1.00f, 0.84f, 0.72f);

    const vec4 orangeMajor(1.00f, 0.46f, 0.04f, 0.18f);
    const vec4 orangeMinor(1.00f, 0.25f, 0.00f, 0.055f);
    const vec4 orangeEdge(1.00f, 0.58f, 0.08f, 0.78f);
    // ---------------------------------------------------------
    // VOXEL_111 anchor chamber.
    //
    // NONE:
    //     center cage remains cyan.
    //
    // Selected injection voxel:
    //     center cage becomes orange to mark BASE anchor.
    // ---------------------------------------------------------
    if (hasInjectionVoxel) {

        drawVolumeBoundaryCage(
            volumeDim,
            majorEvery,
            alphaScale,
            orangeMajor,
            orangeMinor,
            orangeEdge
        );
    }
    else {
        drawVolumeBoundaryCage(
            volumeDim,
            majorEvery,
            alphaScale,
            cyanMajor,
            cyanMinor,
            cyanEdge
        );
    }
    // ---------------------------------------------------------
    // Selected neighboring injection chamber.
    // ---------------------------------------------------------
    if (hasInjectionVoxel) {

        const float chamberStep =
            static_cast<float>(volumeDim);

        const float targetX =
            static_cast<float>(injectionDx) * chamberStep;

        const float targetY =
            static_cast<float>(injectionDy) * chamberStep;

        const float targetZ =
            static_cast<float>(injectionDz) * chamberStep;

        glPushMatrix();
        glTranslatef(targetX, targetY, targetZ);

        drawVolumeBoundaryCage(
            volumeDim,
            majorEvery,
            alphaScale,
            cyanMajor,
            cyanMinor,
            cyanEdge
        );

        glPopMatrix();
        // -----------------------------------------------------
        // Multi-axis injection rail.
        //
        // The rail is drawn as a colored stair-step path:
        //
        //     +X : red
        //     -X : pink
        //     +Y : green
        //     -Y : dark green
        //     +Z : blue
        //     -Z : cyan
        //
        // This gives edge/corner voxels readable compound rails:
        //
        //     120  +Y/-Z       green + cyan
        //     222  +X/+Y/+Z    red + green + blue
        //     000  -X/-Y/-Z    pink + dark green + cyan
        // -----------------------------------------------------
        auto colorForAxis = [](int axis, int sign) -> vec4 {
            // axis 0 = X
            if (axis == 0) {
                if (sign > 0) {
                    return vec4(1.0f, 0.0f, 0.0f, 0.95f);
                }
                return vec4(1.0f, 0.25f, 0.65f, 0.95f);
            }
            // axis 0 = Y
            if (axis == 1) {
                if (sign > 0) {
                    return vec4(0.0f, 1.0, 0.0f, 0.95f);
                }
                return vec4(0.0f, 0.48f, 0.12f, 0.95f);
            }
            // axis 2 = Z
            if (sign > 0) {
                return vec4(0.0f, 0.0f, 1.0f, 0.95f);
            }
            return vec4(0.0f, 1.0f, 1.0f, 0.95f);
        };

        auto drawRailSegment =
            [](const vec3& a, const vec3& b, const vec4& c) {

            glLineWidth(4.0f);
            glColor4f(c.r, c.g, c.b, c.a);
            glBegin(GL_LINES);
            glVertex3f(a.x, a.y, a.z);
            glVertex3f(b.x, b.y, b.z);
            glEnd();
        };

        vec3 cursor(0.0f, 0.0f, 0.0f);
        vec4 lastRailColor(1.0f, 1.0f, 1.0f, 0.95f);

        if (injectionDx != 0) {

            const vec3 next = cursor +
                vec3(static_cast<float>(injectionDx) * chamberStep, 0.0f, 0.0f);

            lastRailColor = colorForAxis(0, injectionDx);
            drawRailSegment(cursor, next, lastRailColor);
            cursor = next;
        }

        if (injectionDy != 0) {

            const vec3 next = cursor +
                vec3(0.0f, static_cast<float>(injectionDy) * chamberStep, 0.0f);

            lastRailColor = colorForAxis(1, injectionDy);
            drawRailSegment(cursor, next, lastRailColor);
            cursor = next;
        }

        if (injectionDz != 0) {

            const vec3 next = cursor +
                vec3(0.0f, 0.0f, static_cast<float>(injectionDz) * chamberStep);

            lastRailColor = colorForAxis(2, injectionDz);
            drawRailSegment(cursor, next, lastRailColor);
            cursor = next;
        }
        // Endpoint tick at the selected voxel center.
        const float tick =
            static_cast<float>(volumeDim) * 0.035f;

        glLineWidth(2.5f);
        glColor4f(
            lastRailColor.r,
            lastRailColor.g,
            lastRailColor.b,
            lastRailColor.a
        );

        glBegin(GL_LINES);
        glVertex3f(targetX - tick, targetY, targetZ);
        glVertex3f(targetX + tick, targetY, targetZ);
        glVertex3f(targetX, targetY - tick, targetZ);
        glVertex3f(targetX, targetY + tick, targetZ);
        glVertex3f(targetX, targetY, targetZ - tick);
        glVertex3f(targetX, targetY, targetZ + tick);
        glEnd();
    }

    // ---------------------------------------------------------
    // Restore normal rendering state.
    // ---------------------------------------------------------
    glLineWidth(1.0f);
    glDisable(GL_BLEND);
    glDepthMask(GL_TRUE);

    glEnable(GL_DEPTH_TEST);
    glMatrixMode(GL_MODELVIEW);

    glPopMatrix();
    glMatrixMode(GL_PROJECTION);

    glPopMatrix();
    glMatrixMode(GL_MODELVIEW);
}

void EuclidRenderer::displayVolumeInjectionEditTargetPreview(
    float thetaRad,
    float phiRad,
    float zs,
    int volumeDim,
    float alphaScale,
    int injectionDx,
    int injectionDy,
    int injectionDz,
    bool editingVoxel1,
    bool sharedOverlapActive) {
    if (volumeDim <= 0) return;

    const bool hasInjectionVoxel =
        injectionDx != 0 ||
        injectionDy != 0 ||
        injectionDz != 0;

    if (!hasInjectionVoxel) return;


    alphaScale =
        std::max(0.0f, std::min(1.0f, alphaScale));

    glViewport(0, 0, m_window_w, m_window_h);

    // ---------------------------------------------------------
    // Projection matching the existing volume overlays.
    // ---------------------------------------------------------
    glMatrixMode(GL_PROJECTION);
    glPushMatrix();
    glLoadIdentity();

    const float aspect =
        (m_window_h > 0)
        ? static_cast<float>(m_window_w) /
        static_cast<float>(m_window_h)
        : 1.0f;

    gluPerspective(m_fov, aspect, 1.0f, 2000.0f);

    // ---------------------------------------------------------
    // Match the CUDA volume camera orientation.
    // ---------------------------------------------------------
    glMatrixMode(GL_MODELVIEW);

    glPushMatrix();
    glLoadIdentity();
    glTranslatef(0.0f, 0.0f, -zs);

    glRotatef(phiRad * 180.0f / static_cast<float>(M_PI),
        1.0f, 0.0f, 0.0f);

    glRotatef(thetaRad * 180.0f / static_cast<float>(M_PI),
        0.0f, 1.0f, 0.0f);

    glUseProgram(0);

    glDisable(GL_TEXTURE_2D);
    glDisable(GL_LIGHTING);
    glDisable(GL_DEPTH_TEST);

    glDepthMask(GL_FALSE);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);

    const int majorEvery = std::max(1, volumeDim / 16);
    const float chamberStep = static_cast<float>(volumeDim);
    const vec3 anchorCenter(0.0f, 0.0f, 0.0f);

    const vec3 injectionCenter(
        static_cast<float>(injectionDx) * chamberStep,
        static_cast<float>(injectionDy) * chamberStep,
        static_cast<float>(injectionDz) * chamberStep
    );
    // ---------------------------------------------------------
    // Local preview-origin shift.
    //
    // This creates the illusion that the selected edit volume is
    // centered without moving the CUDA raycaster camera.
    //
    // Edit { VOLUME_0 }:
    //     previewOrigin = anchor center
    //     anchor remains at origin
    //     injection cage appears at selected voxel position
    //
    // Edit { VOLUME_1 }:
    //     previewOrigin = injection center
    //     injection brush remains visually centered
    //     anchor cage shifts to the opposite side
    // ---------------------------------------------------------
    const vec3 previewOrigin =
        editingVoxel1 && !sharedOverlapActive
        ? injectionCenter
        : anchorCenter;

    const vec4 cyanMajor(0.24f, 1.00f, 0.78f, 0.16f);
    const vec4 cyanMinor(0.10f, 0.82f, 0.66f, 0.045f);
    const vec4 cyanEdge(0.38f, 1.00f, 0.84f, 0.72f);

    const vec4 orangeMajor(1.00f, 0.46f, 0.04f, 0.18f);
    const vec4 orangeMinor(1.00f, 0.25f, 0.00f, 0.055f);
    const vec4 orangeEdge(1.00f, 0.58f, 0.08f, 0.78f);

    // Shift only this overlay's local coordinate frame.
    // The surrounding glPushMatrix/glPopMatrix keeps this isolated.
    glTranslatef(
        -previewOrigin.x,
        -previewOrigin.y,
        -previewOrigin.z
    );

    // ---------------------------------------------------------
    // List [1] behavior:
    //
    // Edit { VOXEL_0 }:
    //     show VOXEL_1 as greenish-cyan helper cage.
    //
    // Edit { VOXEL_1 }:
    //     show VOXEL_0 as neon-orange helper cage.
    // ---------------------------------------------------------
    if (sharedOverlapActive) {

        // Shared contained preview owns one immutable reference frame:
        // the VOLUME_0 cage at the anchor origin. No helper chamber or
        // chamber-to-chamber rail is drawn in this mode.
        drawVolumeBoundaryCage(
            volumeDim,
            majorEvery,
            alphaScale,
            orangeMajor,
            orangeMinor,
            orangeEdge
        );
    }
    else if (!editingVoxel1) {

        glPushMatrix();

        glTranslatef(
            injectionCenter.x,
            injectionCenter.y,
            injectionCenter.z
        );

        drawVolumeBoundaryCage(
            volumeDim,
            majorEvery,
            alphaScale,
            cyanMajor,
            cyanMinor,
            cyanEdge
        );

        glPopMatrix();
    }
    else {

        drawVolumeBoundaryCage(
            volumeDim,
            majorEvery,
            alphaScale,
            orangeMajor,
            orangeMinor,
            orangeEdge
        );
    }

    if (!sharedOverlapActive) {
        // ---------------------------------------------------------
        // Focus marker.
        //
        // This is the checkpoint-3B visual focus target. It does
        // not move the CUDA raycaster yet.
        // ---------------------------------------------------------
        const vec3 focusCenter =
            editingVoxel1
            ? injectionCenter
            : anchorCenter;

        const vec4 focusColor =
            editingVoxel1
            ? vec4(0.38f, 1.00f, 0.84f, 0.95f)
            : vec4(1.00f, 0.95f, 0.72f, 0.95f);

        const float focusTick =
            static_cast<float>(volumeDim) * 0.055f;

        glLineWidth(4.0f);

        glColor4f(
            focusColor.r,
            focusColor.g,
            focusColor.b,
            focusColor.a
        );

        glBegin(GL_LINES);
        glVertex3f(focusCenter.x - focusTick, focusCenter.y, focusCenter.z);
        glVertex3f(focusCenter.x + focusTick, focusCenter.y, focusCenter.z);
        glVertex3f(focusCenter.x, focusCenter.y - focusTick, focusCenter.z);
        glVertex3f(focusCenter.x, focusCenter.y + focusTick, focusCenter.z);
        glVertex3f(focusCenter.x, focusCenter.y, focusCenter.z - focusTick);
        glVertex3f(focusCenter.x, focusCenter.y, focusCenter.z + focusTick);
        glEnd();

        // ---------------------------------------------------------
        // Docking relationship line.
        //
        // VOXEL_0 edit:
        //     faint cyan rail points toward injection chamber.
        //
        // VOXEL_1 edit:
        //     faint orange rail points back toward anchor chamber.
        // ---------------------------------------------------------
        const vec4 railColor =
            editingVoxel1
            ? vec4(1.00f, 0.58f, 0.08f, 0.72f)
            : vec4(0.38f, 1.00f, 0.84f, 0.72f);

        glLineWidth(2.5f);

        glColor4f(
            railColor.r,
            railColor.g,
            railColor.b,
            railColor.a
        );

        glBegin(GL_LINES);
        glVertex3f(anchorCenter.x, anchorCenter.y, anchorCenter.z);
        glVertex3f(injectionCenter.x, injectionCenter.y, injectionCenter.z);
        glEnd();
    }

    // ---------------------------------------------------------
    // Restore normal rendering state.
    // ---------------------------------------------------------
    glLineWidth(1.0f);
    glDisable(GL_BLEND);
    glDepthMask(GL_TRUE);
    glEnable(GL_DEPTH_TEST);
    glMatrixMode(GL_MODELVIEW);
    glPopMatrix();

    glMatrixMode(GL_PROJECTION);
    glPopMatrix();

    glMatrixMode(GL_MODELVIEW);
}

void EuclidRenderer::displaySPMirrorGuides(
    float thetaRad,
    float phiRad,
    float zs,
    int volumeDim,
    int injectionDx,
    int injectionDy,
    int injectionDz,
    bool editingVoxel1,
    bool sharedOverlapActive,
    float railT,
    float brushOffsetX,
    float brushOffsetY,
    float brushOffsetZ) {
    if (volumeDim <= 0 ||
        (injectionDx == 0 && injectionDy == 0 && injectionDz == 0)) return;

    GLint oldProgram = 0;
    glGetIntegerv(GL_CURRENT_PROGRAM, &oldProgram);
    glPushAttrib(GL_ALL_ATTRIB_BITS);
    glViewport(0, 0, m_window_w, m_window_h);
    glMatrixMode(GL_PROJECTION);
    glPushMatrix();
    glLoadIdentity();
    const float aspect = m_window_h > 0
        ? static_cast<float>(m_window_w) / static_cast<float>(m_window_h)
        : 1.0f;
    gluPerspective(m_fov, aspect, 1.0f, 2000.0f);
    glMatrixMode(GL_MODELVIEW);
    glPushMatrix();
    glLoadIdentity();
    glTranslatef(0.0f, 0.0f, -zs);
    glRotatef(phiRad * 180.0f / static_cast<float>(M_PI), 1.0f, 0.0f, 0.0f);
    glRotatef(thetaRad * 180.0f / static_cast<float>(M_PI), 0.0f, 1.0f, 0.0f);
    glUseProgram(0);
    glDisable(GL_TEXTURE_2D);
    glDisable(GL_LIGHTING);
    glDisable(GL_DEPTH_TEST);
    glDepthMask(GL_FALSE);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);

    const vec3 n = normalize(vec3(
        static_cast<float>(injectionDx),
        static_cast<float>(injectionDy),
        static_cast<float>(injectionDz))
    );

    const vec3 seed = fabsf(n.y) < 0.90f ? vec3(0.0f, 1.0f, 0.0f) : vec3(1.0f, 0.0f, 0.0f);
    const vec3 u = normalize(cross(seed, n));
    const vec3 v = normalize(cross(n, u));
    const float half = 0.48f * static_cast<float>(volumeDim);
    const float chamberStep = static_cast<float>(volumeDim);
    const vec3 primaryCenter = n * chamberStep;
    const vec3 mirrorCenter = -primaryCenter;
    railT = std::max(0.0f, std::min(1.0f, railT));
    const vec3 primaryBrushCenter =
        primaryCenter * (1.0f - railT) +
        vec3(brushOffsetX, brushOffsetY, brushOffsetZ);

    const vec3 mirrorBrushCenter = primaryBrushCenter -
        2.0f * dot(primaryBrushCenter, n) * n;

    const vec3 previewOrigin = 
        editingVoxel1 && !sharedOverlapActive
        ? primaryCenter 
        : vec3(0.0f);

    glTranslatef(-previewOrigin.x, -previewOrigin.y, -previewOrigin.z);

    // Stable 3 x 3 plane grid through VOLUME_0 center.
    glLineWidth(1.5f);
    glColor4f(0.55f, 0.70f, 1.0f, sharedOverlapActive ? 0.16f : 0.32f);
    glBegin(GL_LINES);

    for (int i = -3; i <= 3; i++) {
        const float t = half * static_cast<float>(i) / 3.0f;
        const vec3 a = u * t - v * half;
        const vec3 b = u * t + v * half;
        const vec3 c = v * t - u * half;
        const vec3 d = v * t + u * half;
        glVertex3f(a.x, a.y, a.z); glVertex3f(b.x, b.y, b.z);
        glVertex3f(c.x, c.y, c.z); glVertex3f(d.x, d.y, d.z);
    }
    glEnd();

    if (!sharedOverlapActive) {
        // Symmetric routes and opposite helper cage remain visible until both
        // reflected objects fit inside the VOLUME_0 cage.
        glLineWidth(2.25f);
        glBegin(GL_LINES);
        glColor4f(1.0f, 0.40f, 0.04f, 0.72f);
        glVertex3f(0.0f, 0.0f, 0.0f);
        glVertex3f(primaryCenter.x, primaryCenter.y, primaryCenter.z);
        glColor4f(0.05f, 0.88f, 1.0f, 0.72f);
        glVertex3f(0.0f, 0.0f, 0.0f);
        glVertex3f(mirrorCenter.x, mirrorCenter.y, mirrorCenter.z);
        glEnd();

        glPushMatrix();
        glTranslatef(primaryCenter.x, primaryCenter.y, primaryCenter.z);
        drawVolumeBoundaryCage(
            volumeDim, std::max(1, volumeDim / 16), 0.40f,
            vec4(1.0f, 0.40f, 0.04f, 0.17f),
            vec4(1.0f, 0.22f, 0.01f, 0.05f),
            vec4(1.0f, 0.58f, 0.08f, 0.76f));
        glPopMatrix();

        glPushMatrix();
        glTranslatef(mirrorCenter.x, mirrorCenter.y, mirrorCenter.z);
        drawVolumeBoundaryCage(
            volumeDim, std::max(1, volumeDim / 16), 0.45f,
            vec4(0.04f, 0.82f, 1.0f, 0.17f),
            vec4(0.02f, 0.56f, 0.88f, 0.05f),
            vec4(0.10f, 0.92f, 1.0f, 0.78f));
        glPopMatrix();
    }

    // One authored rail position drives both reflected brush markers.
    const float tick = 0.045f * static_cast<float>(volumeDim);
    for (int side = 0; side < 2; side++) {
        const vec3 marker = side == 0 ? primaryBrushCenter : mirrorBrushCenter;
        if (side == 0) glColor4f(1.0f, 0.40f, 0.04f, 0.94f);
        else glColor4f(0.05f, 0.88f, 1.0f, 0.94f);
        glLineWidth(3.0f);
        glBegin(GL_LINES);
        glVertex3f(marker.x - tick, marker.y, marker.z);
        glVertex3f(marker.x + tick, marker.y, marker.z);
        glVertex3f(marker.x, marker.y - tick, marker.z);
        glVertex3f(marker.x, marker.y + tick, marker.z);
        glVertex3f(marker.x, marker.y, marker.z - tick);
        glVertex3f(marker.x, marker.y, marker.z + tick);
        glEnd();
    }

    glMatrixMode(GL_MODELVIEW);
    glPopMatrix();
    glMatrixMode(GL_PROJECTION);
    glPopMatrix();
    glMatrixMode(GL_MODELVIEW);
    glPopAttrib();
    glUseProgram(static_cast<GLuint>(oldProgram));
}

void EuclidRenderer::displayVolumeInjectionRailMarker(
    float thetaRad,
    float phiRad,
    float zs,
    int volumeDim,
    int injectionDx,
    int injectionDy,
    int injectionDz,
    float railT,
    float alphaScale,
    float brushOffsetX,
    float brushOffsetY,
    float brushOffsetZ) {

    if (volumeDim <= 0) return;

    const bool hasInjectionVoxel =
        injectionDx != 0 ||
        injectionDy != 0 ||
        injectionDz != 0;

    if (!hasInjectionVoxel) return;

    railT = std::max(0.0f, std::min(1.0f, railT));
    alphaScale = std::max(0.0f, std::min(1.0f, alphaScale));

    const float chamberStep = static_cast<float>(volumeDim);
    const vec3 anchorCenter(0.0f, 0.0f, 0.0f);

    const vec3 injectionCenter(
        static_cast<float>(injectionDx) * chamberStep,
        static_cast<float>(injectionDy) * chamberStep,
        static_cast<float>(injectionDz) * chamberStep
    );

    const int nonZeroAxes =
        (injectionDx != 0 ? 1 : 0) +
        (injectionDy != 0 ? 1 : 0) +
        (injectionDz != 0 ? 1 : 0);

    const bool straightRail = nonZeroAxes == 1;
    auto straightRailColor = [&]() -> vec4 {

        // +X / -X
        if (injectionDx > 0) {
            return vec4(1.0f, 0.0f, 0.0f, 0.95f);       // red
        }
        if (injectionDx < 0) {
            return vec4(1.0f, 0.25f, 0.65f, 0.95f);     // pink
        }

        // +Y / -Y
        if (injectionDy > 0) {
            return vec4(0.0f, 1.0f, 0.0f, 0.95f);       // green
        }
        if (injectionDy < 0) {
            return vec4(0.0f, 0.48f, 0.12f, 0.95f);    // dark green
        }

        // +Z / -Z
        if (injectionDz > 0) {
            return vec4(0.0f, 0.0f, 1.0f, 0.95f);       // blue
        }

        return vec4(0.0f, 1.0f, 1.0f, 0.95f);           // cyan
    };

    const vec4 railColor =
        straightRail
        ? straightRailColor()
        : vec4(1.0f, 1.0f, 1.0f, 0.95f);               // diagonal = white

    // railT convention:
    //
    //     railT = 0.0 -> rail base starts at injection voxel center
    //     railT = 1.0 -> rail base reaches anchor center
    //
    // VOLUME_1 local offset is applied after the rail placement.
    // This means the brush can ride the rail, then drift locally
    // inside its own injection volume.
    const vec3 railCenter =
        injectionCenter + (anchorCenter - injectionCenter) * railT;

    const vec3 brushLocalOffset(
        brushOffsetX,
        brushOffsetY,
        brushOffsetZ
    );

    const vec3 markerCenter = railCenter + brushLocalOffset;

    glViewport(0, 0, m_window_w, m_window_h);

    // ---------------------------------------------------------
    // Projection matching the existing volume overlays.
    // ---------------------------------------------------------
    glMatrixMode(GL_PROJECTION);
    glPushMatrix();
    glLoadIdentity();

    const float aspect =
        (m_window_h > 0)
        ? static_cast<float>(m_window_w) /
        static_cast<float>(m_window_h)
        : 1.0f;

    gluPerspective(m_fov, aspect, 1.0, 2000.0);

    glMatrixMode(GL_MODELVIEW);
    glPushMatrix();
    glLoadIdentity();

    glTranslatef(0.0f, 0.0f, -zs);

    glRotatef(
        phiRad * 180.0f / static_cast<float>(M_PI),
        1.0f, 0.0f, 0.0f
    );

    glRotatef(
        thetaRad * 180.0f / static_cast<float>(M_PI),
        0.0f, 1.0f, 0.0f
    );

    // ---------------------------------------------------------
    // Overlay state.
    // ---------------------------------------------------------
    glUseProgram(0);
    glDisable(GL_TEXTURE_2D);
    glDisable(GL_LIGHTING);
    glDisable(GL_DEPTH_TEST);
    glDepthMask(GL_FALSE);

    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);

    // ---------------------------------------------------------
    // Full rail: anchor center -> injection voxel center.
    // ---------------------------------------------------------
    glLineWidth(3.0f);
    glColor4f(
        railColor.r,
        railColor.g,
        railColor.b,
        0.32f * alphaScale
    );

    glBegin(GL_LINES);
    glVertex3f(anchorCenter.x, anchorCenter.y, anchorCenter.z);
    glVertex3f(injectionCenter.x, injectionCenter.y, injectionCenter.z);
    glEnd();

    // ---------------------------------------------------------
    // Active rail-depth segment:
    //
    // Shows how far the brush has travelled from the injection
    // voxel toward the anchor.
    // ---------------------------------------------------------
    glLineWidth(5.0f);
    glColor4f(
        railColor.r,
        railColor.g,
        railColor.b,
        0.92f * alphaScale
    );

    glBegin(GL_LINES);
    glVertex3f(injectionCenter.x, injectionCenter.y, injectionCenter.z);
    glVertex3f(markerCenter.x, markerCenter.y, markerCenter.z);
    glEnd();

    // ---------------------------------------------------------
    // Anchor center tick.
    // ---------------------------------------------------------
    const float anchorTick =
        static_cast<float>(volumeDim) * 0.030f;

    glLineWidth(3.0f);
    glColor4f(1.0f, 1.0f, 1.0f, 0.72f * alphaScale);

    glBegin(GL_LINES);
    glVertex3f(-anchorTick, 0.0f, 0.0f);
    glVertex3f(anchorTick, 0.0f, 0.0f);

    glVertex3f(0.0f, -anchorTick, 0.0f);
    glVertex3f(0.0f, anchorTick, 0.0f);

    glVertex3f(0.0f, 0.0f, -anchorTick);
    glVertex3f(0.0f, 0.0f, anchorTick);
    glEnd();

    // ---------------------------------------------------------
    // Moving rail marker.
    //
    // Brush local-offset tether.
    //
    // White mini-cross = rail-positioned brush base.
    // Colored large cross = final brush center after local offset.
    // ---------------------------------------------------------

    const bool hasBrushLocalOffset =
        dot(brushLocalOffset, brushLocalOffset) > 0.0001f;

    if (hasBrushLocalOffset) {
        const float baseTick =
            static_cast<float>(volumeDim) * 0.025f;

        glLineWidth(2.5f);
        glColor4f(1.0f, 1.0f, 1.0f, 0.86f * alphaScale);

        glBegin(GL_LINES);

        // Small white cross at railCenter.
        glVertex3f(railCenter.x - baseTick, railCenter.y, railCenter.z);
        glVertex3f(railCenter.x + baseTick, railCenter.y, railCenter.z);

        glVertex3f(railCenter.x, railCenter.y - baseTick, railCenter.z);
        glVertex3f(railCenter.x, railCenter.y + baseTick, railCenter.z);

        glVertex3f(railCenter.x, railCenter.y, railCenter.z - baseTick);
        glVertex3f(railCenter.x, railCenter.y, railCenter.z + baseTick);

        // Tether from rail center to final brush marker.
        glVertex3f(railCenter.x, railCenter.y, railCenter.z);
        glVertex3f(markerCenter.x, markerCenter.y, markerCenter.z);

        glEnd();
    }

    const float markerTick =
        static_cast<float>(volumeDim) * 0.055f;

    glLineWidth(5.0f);
    glColor4f(
        railColor.r,
        railColor.g,
        railColor.b,
        1.0f * alphaScale
    );

    glBegin(GL_LINES);

    // X tick.
    glVertex3f(markerCenter.x - markerTick, markerCenter.y, markerCenter.z);
    glVertex3f(markerCenter.x + markerTick, markerCenter.y, markerCenter.z);

    // Y tick.
    glVertex3f(markerCenter.x, markerCenter.y - markerTick, markerCenter.z);
    glVertex3f(markerCenter.x, markerCenter.y + markerTick, markerCenter.z);

    // Z tick.
    glVertex3f(markerCenter.x, markerCenter.y, markerCenter.z - markerTick);
    glVertex3f(markerCenter.x, markerCenter.y, markerCenter.z + markerTick);

    glEnd();

    // ---------------------------------------------------------
    // Restore state.
    // ---------------------------------------------------------
    glLineWidth(1.0f);

    glDisable(GL_BLEND);
    glDepthMask(GL_TRUE);
    glEnable(GL_DEPTH_TEST);

    glMatrixMode(GL_MODELVIEW);
    glPopMatrix();

    glMatrixMode(GL_PROJECTION);
    glPopMatrix();

    glMatrixMode(GL_MODELVIEW);
}

void EuclidRenderer::displayVolumeOffsetGrid(
    float thetaRad,
    float phiRad,
    float zs,
    int volumeDim,
    VolumeOffsetAxis offsetAxis,
    float normalizedIncrement,
    float normalizedOffsetX,
    float normalizedOffsetY,
    float normalizedOffsetZ,
    const vector<unsigned char>& boundaryMask,
    unsigned int boundaryFaceStride) {

    if (volumeDim <= 0) return;

    glViewport(0, 0, m_window_w, m_window_h);

    glMatrixMode(GL_PROJECTION);
    glPushMatrix();
    glLoadIdentity();

    const float aspect =
        (m_window_h > 0)
        ? static_cast<float>(m_window_w) /
        static_cast<float>(m_window_h)
        : 1.0f;

    // Match the existing volume-space OpenGL overlays.
    gluPerspective(m_fov, aspect, 1.0, 2000.0);
    glMatrixMode(GL_MODELVIEW);
    glPushMatrix();
    glLoadIdentity();

    glTranslatef(0.0f, 0.0f, -zs);
    glRotatef(
        phiRad * 180.0f / static_cast<float>(M_PI),
        1.0f, 0.0f, 0.0f
    );
    glRotatef(
        thetaRad * 180.0f / static_cast<float>(M_PI),
        0.0f, 1.0f, 0.0f
    );

    glUseProgram(0);
    glDisable(GL_TEXTURE_2D);
    glDisable(GL_LIGHTING);

    // The CUDA volume is screen-space, so the grid is rendered
    // as transparent overlay geometry.
    glDisable(GL_DEPTH_TEST);
    glDepthMask(GL_FALSE);

    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);

    // The permanent six-sided voxel-domain cage.
    //
    // Sixteen major sections per dimension gives:
    //     128-volume -> major line every 8 voxels
    //      64-volume -> major line every 4 voxels
    const int boundaryMajorEvery = std::max(1, volumeDim / 16);

    // Draw the faint fixed volume-domain cage first.
    drawVolumeBoundaryCage(
        volumeDim,
        boundaryMajorEvery
    );

    drawVolumeOffsetGridPlane(
        volumeDim,
        offsetAxis,
        normalizedIncrement
    );

    // Redraw only unsafe cage patches in neon orange.
    drawVolumeBoundaryContactPatches(
        volumeDim,
        boundaryMask,
        boundaryFaceStride
    );

    drawVolumeOffsetMarkers(
        volumeDim,
        offsetAxis,
        normalizedOffsetX,
        normalizedOffsetY,
        normalizedOffsetZ
    );

    glDisable(GL_BLEND);
    glDepthMask(GL_TRUE);
    glEnable(GL_DEPTH_TEST);

    glMatrixMode(GL_MODELVIEW);
    glPopMatrix();

    glMatrixMode(GL_PROJECTION);
    glPopMatrix();

    glMatrixMode(GL_MODELVIEW);
}

// =============================================================================
// SHADER PROGRAM COMPILATION
// =============================================================================
GLuint EuclidRenderer::_compileProgram(
    const char* vsource,
    const char* fsource,
    const char* secondaryAttributeName,
    const char* programLabel) {

    const char* safeLabel =
        (programLabel && programLabel[0] != '\0')
        ? programLabel
        : "unnamed program";

    // ---------------------------------------------------------
    // Validate shader source.
    // ---------------------------------------------------------
    if (!vsource || !fsource) {

        printf(
            "[EuclidRenderer] Cannot compile %s: "
            "shader source is null.\n",
            safeLabel
        );

        return 0;
    }

    // ---------------------------------------------------------
    // Create shader objects.
    // ---------------------------------------------------------
    GLuint vertexShaderObject = glCreateShader(GL_VERTEX_SHADER);
    GLuint fragmentShaderObject = glCreateShader(GL_FRAGMENT_SHADER);

    if (!vertexShaderObject || !fragmentShaderObject) {

        printf(
            "[EuclidRenderer] Cannot compile %s: "
            "glCreateShader failed.\n",
            safeLabel
        );

        if (vertexShaderObject) {

            glDeleteShader(vertexShaderObject);
        }

        if (fragmentShaderObject) {

            glDeleteShader(fragmentShaderObject);
        }

        return 0;
    }


    // ---------------------------------------------------------
    // Compile vertex shader.
    // ---------------------------------------------------------
    glShaderSource(
        vertexShaderObject,
        1,
        &vsource,
        nullptr
    );

    glCompileShader(vertexShaderObject);
    GLint vertexCompiled = GL_FALSE;

    glGetShaderiv(
        vertexShaderObject,
        GL_COMPILE_STATUS,
        &vertexCompiled
    );

    if (vertexCompiled != GL_TRUE) {

        GLint logLength = 0;

        glGetShaderiv(
            vertexShaderObject,
            GL_INFO_LOG_LENGTH,
            &logLength
        );


        vector<char> log((std::max)(1, logLength));

        glGetShaderInfoLog(
            vertexShaderObject,
            static_cast<GLsizei>(log.size()),
            nullptr,
            log.data()
        );

        printf(
            "[EuclidRenderer] Failed to compile "
            "%s vertex shader:\n%s\n",
            safeLabel,
            log.data()
        );

        glDeleteShader(vertexShaderObject);
        glDeleteShader(fragmentShaderObject);

        return 0;
    }

    // ---------------------------------------------------------
    // Compile fragment shader.
    // ---------------------------------------------------------
    glShaderSource(
        fragmentShaderObject,
        1,
        &fsource,
        nullptr
    );

    glCompileShader(fragmentShaderObject);

    GLint fragmentCompiled = GL_FALSE;

    glGetShaderiv(
        fragmentShaderObject,
        GL_COMPILE_STATUS,
        &fragmentCompiled
    );

    if (fragmentCompiled != GL_TRUE) {

        GLint logLength = 0;

        glGetShaderiv(
            fragmentShaderObject,
            GL_INFO_LOG_LENGTH,
            &logLength
        );

        vector<char> log((std::max)(1, logLength));

        glGetShaderInfoLog(
            fragmentShaderObject,
            static_cast<GLsizei>(log.size()),
            nullptr,
            log.data()
        );

        printf(
            "[EuclidRenderer] Failed to compile "
            "%s fragment shader:\n%s\n",
            safeLabel,
            log.data()
        );

        glDeleteShader(vertexShaderObject);
        glDeleteShader(fragmentShaderObject);

        return 0;
    }

    // ---------------------------------------------------------
    // Create and link program.
    // ---------------------------------------------------------
    GLuint program = glCreateProgram();

    if (!program) {

        printf(
            "[EuclidRenderer] Cannot link %s: "
            "glCreateProgram failed.\n",
            safeLabel
        );

        glDeleteShader(vertexShaderObject);
        glDeleteShader(fragmentShaderObject);

        return 0;
    }

    glAttachShader(program, vertexShaderObject);
    glAttachShader(program, fragmentShaderObject);    

    // ---------------------------------------------------------
    // Preserve Ver004 attribute layout.
    //
    // Attribute 0:
    //     vertex position
    //
    // Attribute 1:
    //     radius for particle programs
    //     normal for OBJ mesh program
    // ---------------------------------------------------------
    glBindAttribLocation(program, 0, "position");

    if (secondaryAttributeName && secondaryAttributeName[0] != '\0') {

        glBindAttribLocation(
            program,
            1,
            secondaryAttributeName
        );
    }

    glLinkProgram(program);

    // ---------------------------------------------------------
    // Validate program link.
    // ---------------------------------------------------------
    GLint linkSuccess = GL_FALSE;

    glGetProgramiv(
        program,
        GL_LINK_STATUS,
        &linkSuccess
    );

    if (linkSuccess != GL_TRUE) {

        GLint logLength = 0;

        glGetProgramiv(
            program,
            GL_INFO_LOG_LENGTH,
            &logLength
        );

        vector<char> log((std::max)(1, logLength));

        glGetProgramInfoLog(
            program,
            static_cast<GLsizei>(log.size()),
            nullptr,
            log.data()
        );

        printf(
            "[EuclidRenderer] Failed to link %s:\n%s\n",
            safeLabel,
            log.data()
        );

        glDetachShader(program, vertexShaderObject);
        glDetachShader(program, fragmentShaderObject);

        glDeleteShader(vertexShaderObject);
        glDeleteShader(fragmentShaderObject);

        glDeleteProgram(program);

        return 0;
    }

    // ---------------------------------------------------------
    // Shader objects are no longer needed after linking.
    // ---------------------------------------------------------
    glDetachShader(program, vertexShaderObject);
    glDetachShader(program, fragmentShaderObject);

    glDeleteShader(vertexShaderObject);
    glDeleteShader(fragmentShaderObject);

    printf(
        "[EuclidRenderer] Shader program ready: %s "
        "(program=%u, attribute1=%s)\n",
        safeLabel,
        static_cast<unsigned int>(program),
        secondaryAttributeName
        ? secondaryAttributeName
        : "none"
    );

    return program;
}

void EuclidRenderer::drawParticleSphere(
    GLuint program,
    const float pos[4],
    float radius,
    const float color[4],
    bool emissiveBlend,
    const vec3& lightDirection) {

    if (!program) return;

    glUseProgram(program);
    if (program == m_program0)
        glUniform3fv(glGetUniformLocation(program, "uLightDir"), 1, &lightDirection.x);

    glEnable(GL_DEPTH_TEST);
    glEnable(GL_POINT_SPRITE_ARB);
    glTexEnvi(GL_POINT_SPRITE_ARB, GL_COORD_REPLACE_ARB, GL_TRUE);

    glEnable(GL_VERTEX_PROGRAM_POINT_SIZE_NV);

    if (emissiveBlend) {
        glEnable(GL_BLEND);
        glBlendFunc(GL_SRC_ALPHA, GL_ONE);
        glDepthMask(GL_FALSE);
        glDepthFunc(GL_LEQUAL);
    }
    else {
        glDisable(GL_BLEND);
        glDepthMask(GL_TRUE);
        glDepthFunc(GL_LESS);
    }

    const float pointScale =
        m_window_h / tanf(
            m_fov * 0.5f *
            static_cast<float>(M_PI) / 180.0f
        );

    GLint pointScaleLoc =
        glGetUniformLocation(program, "pointScale");

    if (pointScaleLoc >= 0) {
        glUniform1f(pointScaleLoc, pointScale);
    }

    // Position VBO.
    glBindBuffer(GL_ARRAY_BUFFER, m_particlePosVBO);
    glBufferData(
        GL_ARRAY_BUFFER,
        sizeof(float) * 4,
        pos,
        GL_DYNAMIC_DRAW
    );

    glVertexPointer(4, GL_FLOAT, 0, nullptr);
    glEnableClientState(GL_VERTEX_ARRAY);

    // Radius VBO.
    glBindBuffer(GL_ARRAY_BUFFER, m_particleRadVBO);
    glBufferData(
        GL_ARRAY_BUFFER,
        sizeof(float),
        &radius,
        GL_DYNAMIC_DRAW
    );

    glEnableVertexAttribArrayARB(1);
    glVertexAttribPointerARB(
        1,
        1,
        GL_FLOAT,
        GL_FALSE,
        0,
        nullptr
    );

    // Color VBO.
    glBindBuffer(GL_ARRAY_BUFFER, m_particleColorVBO);
    glBufferData(
        GL_ARRAY_BUFFER,
        sizeof(float) * 4,
        color,
        GL_DYNAMIC_DRAW
    );

    glColorPointer(4, GL_FLOAT, 0, nullptr);
    glEnableClientState(GL_COLOR_ARRAY);

    glDrawArrays(GL_POINTS, 0, 1);

    glDisableClientState(GL_VERTEX_ARRAY);
    glDisableClientState(GL_COLOR_ARRAY);
    glDisableVertexAttribArrayARB(1);

    glBindBuffer(GL_ARRAY_BUFFER, 0);

    glDepthFunc(GL_LESS);
    glDepthMask(GL_TRUE);
    glDisable(GL_BLEND);
    glDisable(GL_POINT_SPRITE_ARB);

    glUseProgram(0);
}

void EuclidRenderer::computeParticleMeshBounds(ParticleMesh& mesh) {
    if (mesh.vertices.empty()) {
        mesh.minimum = vec3(0.0f);
        mesh.maximum = vec3(0.0f);
        mesh.center = vec3(0.0f);
        mesh.maxExtent = 1.0f;
        return;
    }

    vec3 mn = mesh.vertices[0];
    vec3 mx = mesh.vertices[0];

    for (const vec3& v : mesh.vertices) {
        mn.x = std::min(mn.x, v.x);
        mn.y = std::min(mn.y, v.y);
        mn.z = std::min(mn.z, v.z);

        mx.x = std::max(mx.x, v.x);
        mx.y = std::max(mx.y, v.y);
        mx.z = std::max(mx.z, v.z);
    }

    mesh.minimum = mn;
    mesh.maximum = mx;
    mesh.center = 0.5f * (mn + mx);

    const vec3 extent = mx - mn;

    mesh.maxExtent = std::max(
        0.000001f,
        std::max(extent.x, std::max(extent.y, extent.z))
    );
}

void EuclidRenderer::drawParticleWireSphere(
    const ParticleProxy3D& p,
    const float4& color,
    float lineWidth,
    float alpha,
    bool overlay) {

    if (p.radius <= 0.0f) return;

    GLint oldProgram = 0;
    glGetIntegerv(GL_CURRENT_PROGRAM, &oldProgram);

    glPushAttrib(
        GL_ENABLE_BIT |
        GL_POLYGON_BIT |
        GL_DEPTH_BUFFER_BIT |
        GL_COLOR_BUFFER_BIT |
        GL_CURRENT_BIT |
        GL_LIGHTING_BIT |
        GL_LINE_BIT |
        GL_TEXTURE_BIT
    );

    glUseProgram(0);
    glDisable(GL_TEXTURE_2D);
    glDisable(GL_POINT_SPRITE_ARB);
    glDisable(GL_LIGHTING);
    glDisable(GL_CULL_FACE);

    glEnable(GL_DEPTH_TEST);
    glDepthMask(overlay ? GL_FALSE : GL_TRUE);
    glDepthFunc(overlay ? GL_LEQUAL : GL_LESS);

    if (alpha < 1.0f) {
        glEnable(GL_BLEND);
        glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    }
    else {
        glDisable(GL_BLEND);
    }

    glPolygonMode(GL_FRONT_AND_BACK, GL_LINE);
    glLineWidth(lineWidth);
    glColor4f(color.x, color.y, color.z, alpha);

    glPushMatrix();
    glTranslatef(p.position.x, p.position.y, p.position.z);

    constexpr int kSegments = 32;
    constexpr int kStacks = 12;

    // Latitude rings.
    for (int stack = 1; stack < kStacks; stack++) {
        const float phi =
            -0.5f * static_cast<float>(M_PI) +
            static_cast<float>(M_PI) *
            static_cast<float>(stack) /
            static_cast<float>(kStacks);

        const float y = p.radius * sinf(phi);
        const float ringRadius = p.radius * cosf(phi);

        glBegin(GL_LINE_LOOP);
        for (int segment = 0; segment < kSegments; segment++) {
            const float theta =
                2.0f * static_cast<float>(M_PI) *
                static_cast<float>(segment) /
                static_cast<float>(kSegments);

            glVertex3f(
                ringRadius * cosf(theta),
                y,
                ringRadius * sinf(theta)
            );
        }
        glEnd();
    }

    // Longitude arcs.
    const int longitudeCount = kSegments / 2;
    for (int longitude = 0; longitude < longitudeCount; longitude++) {
        const float theta =
            2.0f * static_cast<float>(M_PI) *
            static_cast<float>(longitude) /
            static_cast<float>(longitudeCount);

        glBegin(GL_LINE_STRIP);
        for (int stack = 0; stack <= kStacks; stack++) {
            const float phi =
                -0.5f * static_cast<float>(M_PI) +
                static_cast<float>(M_PI) *
                static_cast<float>(stack) /
                static_cast<float>(kStacks);

            const float ringRadius = p.radius * cosf(phi);

            glVertex3f(
                ringRadius * cosf(theta),
                p.radius * sinf(phi),
                ringRadius * sinf(theta)
            );
        }
        glEnd();
    }

    glPopMatrix();
    glPopAttrib();
    glUseProgram(static_cast<GLuint>(oldProgram));
}

void EuclidRenderer::drawParticleRenderCage(const ParticleProxy3D& p) {

    if (p.radius <= 0.0f) return;

    GLint oldProgram = 0;
    glGetIntegerv(GL_CURRENT_PROGRAM, &oldProgram);

    glPushAttrib(
        GL_ENABLE_BIT |
        GL_POLYGON_BIT |
        GL_DEPTH_BUFFER_BIT |
        GL_COLOR_BUFFER_BIT |
        GL_CURRENT_BIT |
        GL_LIGHTING_BIT |
        GL_LINE_BIT |
        GL_TEXTURE_BIT
    );

    glUseProgram(0);
    glDisable(GL_TEXTURE_2D);
    glDisable(GL_POINT_SPRITE_ARB);
    glDisable(GL_LIGHTING);
    glDisable(GL_CULL_FACE);

    glEnable(GL_DEPTH_TEST);
    glDepthMask(GL_FALSE);
    glDepthFunc(GL_LEQUAL);

    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);

    glPolygonMode(GL_FRONT_AND_BACK, GL_LINE);
    glLineWidth(1.5f);
    glColor4f(1.0f, 0.88f, 0.25f, 0.82f);

    const float x0 = p.position.x - p.radius;
    const float x1 = p.position.x + p.radius;
    const float y0 = p.position.y - p.radius;
    const float y1 = p.position.y + p.radius;
    const float z0 = p.position.z - p.radius;
    const float z1 = p.position.z + p.radius;

    const float corners[8][3] = {
        { x0, y0, z0 },
        { x1, y0, z0 },
        { x1, y1, z0 },
        { x0, y1, z0 },
        { x0, y0, z1 },
        { x1, y0, z1 },
        { x1, y1, z1 },
        { x0, y1, z1 }
    };

    const int edges[12][2] = {
        { 0, 1 }, { 1, 2 }, { 2, 3 }, { 3, 0 },
        { 4, 5 }, { 5, 6 }, { 6, 7 }, { 7, 4 },
        { 0, 4 }, { 1, 5 }, { 2, 6 }, { 3, 7 }
    };

    glBegin(GL_LINES);
    for (const auto& edge : edges) {
        const float* a = corners[edge[0]];
        const float* b = corners[edge[1]];
        glVertex3f(a[0], a[1], a[2]);
        glVertex3f(b[0], b[1], b[2]);
    }
    glEnd();

    glPopAttrib();
    glUseProgram(static_cast<GLuint>(oldProgram));
}

void EuclidRenderer::drawParticleMeshOBJ(
    const ParticleProxy3D& p,
    const float4& color,
    bool selected,
    bool fillMeshBounds,
    bool wireframe) {

    if (!hasParticleMeshOBJ()) return;
    if (!m_meshProgram) return;
    if (m_particleMesh.maxExtent <= 0.0f || p.radius <= 0.0f) return;

    const float targetDiameter = 2.0f * p.radius;
    const float fillScale = targetDiameter / m_particleMesh.maxExtent;

    // DEFAULT preserves authored unit scale when it already fits, and only
    // shrinks oversized meshes. FILL expands or shrinks uniformly until the
    // longest authored dimension reaches the particle-bound cage.
    const float meshScale = fillMeshBounds
        ? fillScale
        : std::min(1.0f, fillScale);

    drawMesh(m_particleMesh, vec3(p.position.x, p.position.y, p.position.z),
        meshScale, m_particleMesh.center, color, selected, wireframe);
}

void EuclidRenderer::drawMesh(const ParticleMesh& mesh, const vec3& position, float scale,
    const vec3& pivot, const float4& color, bool selected, bool wireframe) {
    if (!mesh.loaded || !mesh.vbo || !m_meshProgram) return;
    GLint oldProgram = 0;

    glGetIntegerv(
        GL_CURRENT_PROGRAM,
        &oldProgram
    );

    glPushAttrib(
        GL_ENABLE_BIT |
        GL_POLYGON_BIT |
        GL_DEPTH_BUFFER_BIT |
        GL_COLOR_BUFFER_BIT |
        GL_CURRENT_BIT |
        GL_LIGHTING_BIT |
        GL_LINE_BIT
    );

    glPushClientAttrib(
        GL_CLIENT_VERTEX_ARRAY_BIT
    );

    glDisable(GL_TEXTURE_2D);
    glDisable(GL_POINT_SPRITE_ARB);
    glDisable(GL_LIGHTING);
    glDisable(GL_CULL_FACE);

    glEnable(GL_DEPTH_TEST);
    glDepthMask(GL_TRUE);
    glDepthFunc(GL_LESS);

    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);

    glPushMatrix();
    glTranslatef(position.x, position.y, position.z);
    glScalef(scale, scale, scale);
    glTranslatef(-pivot.x, -pivot.y, -pivot.z);

    glUseProgram(m_meshProgram);

    if (m_meshColorLocation >= 0) {
        glUniform4f(
            m_meshColorLocation,
            color.x,
            color.y,
            color.z,
            color.w
        );
    }

    if (m_meshLightDirLocation >= 0) {
        glUniform3fv(m_meshLightDirLocation, 1, &m_globalLightDir.x);
    }
    // Restore the fill after an unlit selection outline or wireframe pass.
    if (m_meshAmbientLocation >= 0) glUniform1f(m_meshAmbientLocation, 0.18f);

    glBindBuffer(GL_ARRAY_BUFFER, mesh.vbo);

    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(ParticleMeshVertex),
        reinterpret_cast<const GLvoid*>(offsetof(ParticleMeshVertex, position)));

    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, sizeof(ParticleMeshVertex),
        reinterpret_cast<const GLvoid*>(offsetof(ParticleMeshVertex, normal)));

    if (m_meshTexcoordAttributeLocation >= 0) {
        glEnableVertexAttribArray(static_cast<GLuint>(m_meshTexcoordAttributeLocation));
        glVertexAttribPointer(static_cast<GLuint>(m_meshTexcoordAttributeLocation),
            2, GL_FLOAT, GL_FALSE, sizeof(ParticleMeshVertex),
            reinterpret_cast<const GLvoid*>(offsetof(ParticleMeshVertex, texcoord)));
    }

    auto findTextureHandle = [&](const std::string& id) {
        for (const ParticleMeshTexture& texture : mesh.textures) {
            if (texture.id == id) return texture.handle;
        }
        return static_cast<GLuint>(0);
    };

    auto drawRanges = [&](bool selectionOverride) {
        const bool ranged = !mesh.ranges.empty();
        const size_t count = ranged ? mesh.ranges.size() : 1u;
        for (size_t rangeIndex = 0; rangeIndex < count; ++rangeIndex) {
            const ParticleMeshDrawRange fallback{ 0, mesh.vertexCount, 0u };
            const ParticleMeshDrawRange& range = ranged
                ? mesh.ranges[rangeIndex]
                : fallback;
            const vitru::MaterialSlot* material =
                range.materialIndex < mesh.materials.size()
                ? &mesh.materials[range.materialIndex]
                : nullptr;
            GLuint textureHandle = material
                ? findTextureHandle(material->baseColorTextureId)
                : 0;
            GLuint emissiveHandle = material
                ? findTextureHandle(material->emissiveTextureId)
                : 0;
            const bool useTexture = textureHandle != 0 &&
                m_meshTexcoordAttributeLocation >= 0 && !selectionOverride;
            const bool useEmissive = emissiveHandle != 0 &&
                m_meshTexcoordAttributeLocation >= 0 && !selectionOverride;
            glActiveTexture(GL_TEXTURE0);
            glBindTexture(GL_TEXTURE_2D,
                useTexture ? textureHandle : mesh.whiteTexture);
            if (m_meshUseTextureLocation >= 0)
                glUniform1i(m_meshUseTextureLocation, useTexture ? 1 : 0);
            if (m_meshSamplerLocation >= 0)
                glUniform1i(m_meshSamplerLocation, 0);
            if (m_meshAlphaMaskLocation >= 0)
                glUniform1i(m_meshAlphaMaskLocation,
                    material && material->alphaMode == vitru::AlphaMode::Mask &&
                    !selectionOverride ? 1 : 0);
            if (m_meshAlphaCutoffLocation >= 0)
                glUniform1f(m_meshAlphaCutoffLocation,
                    material ? material->alphaCutoff : 0.5f);
            glActiveTexture(GL_TEXTURE1);
            glBindTexture(GL_TEXTURE_2D,
                useEmissive ? emissiveHandle : mesh.whiteTexture);
            if (m_meshEmissiveSamplerLocation >= 0)
                glUniform1i(m_meshEmissiveSamplerLocation, 1);
            if (m_meshUseEmissiveLocation >= 0)
                glUniform1i(m_meshUseEmissiveLocation, useEmissive ? 1 : 0);
            if (m_meshEmissiveFactorLocation >= 0) {
                if (material && !selectionOverride)
                    glUniform3f(m_meshEmissiveFactorLocation,
                        material->emissiveFactor[0],
                        material->emissiveFactor[1],
                        material->emissiveFactor[2]);
                else glUniform3f(m_meshEmissiveFactorLocation, 0.0f, 0.0f, 0.0f);
            }
            if (m_meshEmissiveIntensityLocation >= 0)
                glUniform1f(m_meshEmissiveIntensityLocation,
                    material && !selectionOverride ? material->emissiveIntensity : 0.0f);
            glActiveTexture(GL_TEXTURE0);
            if (m_meshColorLocation >= 0) {
                if (selectionOverride) {
                    glUniform4f(m_meshColorLocation,
                        1.0f, 0.55f, 0.06f, 0.95f);
                }
                else if (material) {
                    const float tintR = useTexture ? 1.0f : color.x;
                    const float tintG = useTexture ? 1.0f : color.y;
                    const float tintB = useTexture ? 1.0f : color.z;
                    glUniform4f(m_meshColorLocation,
                        material->baseColorFactor[0] * tintR,
                        material->baseColorFactor[1] * tintG,
                        material->baseColorFactor[2] * tintB,
                        material->baseColorFactor[3] * color.w);
                }
            }
            glDrawArrays(GL_TRIANGLES, range.firstVertex, range.vertexCount);
        }
    };

    if (wireframe) {
        if (selected && m_meshColorLocation >= 0) {
            glUniform4f(
                m_meshColorLocation,
                1.0f,
                0.55f,
                0.06f,
                1.0f
            );
        }

        if (m_meshAmbientLocation >= 0) {
            glUniform1f(m_meshAmbientLocation, 1.0f);
        }

        glPolygonMode(GL_FRONT_AND_BACK, GL_LINE);
        glLineWidth(selected ? 1.8f : 1.35f);
        drawRanges(selected);
    }
    else {
        // Filled shaded mesh pass.
        glPolygonMode(GL_FRONT_AND_BACK, GL_FILL);
        drawRanges(false);

        // Selected mesh outline.
        if (selected) {

            if (m_meshColorLocation >= 0) {
                glUniform4f(
                    m_meshColorLocation,
                    1.0f,
                    0.55f,
                    0.06f,
                    0.95f
                );
            }

            // An ambient value of 1 makes the outline unlit,
            // preserving a consistent neon-orange selection color.
            if (m_meshAmbientLocation >= 0) {
                glUniform1f(m_meshAmbientLocation, 1.0f);
            }

            glEnable(GL_POLYGON_OFFSET_LINE);
            glPolygonOffset(-1.0f, -1.0f);
            glPolygonMode(GL_FRONT_AND_BACK, GL_LINE);

            glLineWidth(1.5f);
            glDepthFunc(GL_LEQUAL);
            drawRanges(true);

            glDepthFunc(GL_LESS);
            glPolygonMode(GL_FRONT_AND_BACK, GL_FILL);
            glDisable(GL_POLYGON_OFFSET_LINE);
        }
    }

    glBindTexture(GL_TEXTURE_2D, 0);
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, 0);
    glActiveTexture(GL_TEXTURE0);
    if (m_meshTexcoordAttributeLocation >= 0)
        glDisableVertexAttribArray(static_cast<GLuint>(m_meshTexcoordAttributeLocation));
    glDisableVertexAttribArray(1);
    glDisableVertexAttribArray(0);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    glUseProgram(static_cast<GLuint>(oldProgram));

    glPopMatrix();

    glPopClientAttrib();
    glPopAttrib();
}

void EuclidRenderer::drawStaticParticleTargetPreview(
    float previewRadius,
    bool showCollisionRadius) {

    if (!hasParticleMeshOBJ() || previewRadius <= 0.0f) return;

    ParticleProxy3D previewParticle;
    previewParticle.position = make_float4(0.0f, 0.0f, 0.0f, 1.0f);
    previewParticle.radius = previewRadius;

    drawParticleMeshOBJ(
        previewParticle,
        make_float4(1.0f, 1.0f, 1.0f, 1.0f),
        false,
        true,
        false);

    if (showCollisionRadius) {
        drawParticleWireSphere(
            previewParticle,
            make_float4(0.15f, 0.95f, 1.0f, 1.0f),
            2.25f,
            0.92f,
            true);
    }
}

void EuclidRenderer::drawVolumeBoundaryCage(
    int volumeDim,
    int majorEvery,
    float alphaScale,
    const vec4& majorColor,
    const vec4& minorColor,
    const vec4& edgeColor) {

    if (volumeDim <= 0) return;
    alphaScale = std::max(0.0f, std::min(1.0f, alphaScale));

    const int divisions =
        std::max(1, volumeDim);

    majorEvery = std::max(1, majorEvery);

    const float halfExtent =
        0.5f * static_cast<float>(volumeDim);

    // For a 128^3 volume:
    //
    //     halfExtent = 64
    //     divisions  = 128
    //     cellStep   = 1 voxel
    //
    // Each visible face therefore contains a 128 x 128
    // square lattice. Later, contact patches can be drawn
    // over individual squares without rebuilding the base cage.
    const float cellStep =
        (2.0f * halfExtent) / static_cast<float>(divisions);

    // ---------------------------------------------------------
    // Six face grids.
    //
    // Only interior lines are drawn here. The twelve outer
    // cube edges are drawn separately afterward so shared
    // edges are not repeatedly blended by neighboring faces.
    // ---------------------------------------------------------
    glLineWidth(1.0f);
    glBegin(GL_LINES);

    for (int i = 1; i < divisions; i++) {

        const float position =
            -halfExtent + static_cast<float>(i) * cellStep;

        const bool major =
            (i % majorEvery) == 0;

        if (major) {
            // Major boundary-grid line:
            // brighter greenish cyan.
            glColor4f(
                majorColor.r,
                majorColor.g,
                majorColor.b,
                majorColor.a * alphaScale
            );
        }
        else {
            // Minor voxel line:
            // deliberately faint because all six faces remain
            // visible through the screen-space volume render.
            glColor4f(
                minorColor.r,
                minorColor.g,
                minorColor.b,
                minorColor.a * alphaScale
            );
        }

        // =====================================================
        // -Z FACE
        // =====================================================

        // X-parallel line.
        glVertex3f(-halfExtent, position, -halfExtent);
        glVertex3f(halfExtent, position, -halfExtent);

        // Y-parallel line.
        glVertex3f(position, -halfExtent, -halfExtent);
        glVertex3f(position, halfExtent, -halfExtent);

        // =====================================================
        // +Z FACE
        // =====================================================

        // X-parallel line.
        glVertex3f(-halfExtent, position, halfExtent);
        glVertex3f(halfExtent, position, halfExtent);

        // Y-parallel line.
        glVertex3f(position, -halfExtent, halfExtent);
        glVertex3f(position, halfExtent, halfExtent);

        // =====================================================
        // -Y FACE
        // =====================================================

        // X-parallel line.
        glVertex3f(-halfExtent, -halfExtent, position);
        glVertex3f(halfExtent, -halfExtent, position);

        // Z-parallel line.
        glVertex3f(position, -halfExtent, -halfExtent);
        glVertex3f(position, -halfExtent, halfExtent);

        // =====================================================
        // +Y FACE
        // =====================================================

        // X-parallel line.
        glVertex3f(-halfExtent, halfExtent, position);
        glVertex3f(halfExtent, halfExtent, position);

        // Z-parallel line.
        glVertex3f(position, halfExtent, -halfExtent);
        glVertex3f(position, halfExtent, halfExtent);

        // =====================================================
        // -X FACE
        // =====================================================

        // Y-parallel line.
        glVertex3f(-halfExtent, -halfExtent, position);
        glVertex3f(-halfExtent, halfExtent, position);

        // Z-parallel line.
        glVertex3f(-halfExtent, position, -halfExtent);
        glVertex3f(-halfExtent, position, halfExtent);

        // =====================================================
        // +X FACE
        // =====================================================

        // Y-parallel line.
        glVertex3f(halfExtent, -halfExtent, position);
        glVertex3f(halfExtent, halfExtent, position);

        // Z-parallel line.
        glVertex3f(halfExtent, position, -halfExtent);
        glVertex3f(halfExtent, position, halfExtent);
    }

    glEnd();

    // ---------------------------------------------------------
    // Twelve outer cube edges.
    // ---------------------------------------------------------
    glLineWidth(2.0f);
    glColor4f(
        edgeColor.r,
        edgeColor.g,
        edgeColor.b,
        edgeColor.a * alphaScale
    );

    glBegin(GL_LINES);

    // -Z square.
    glVertex3f(-halfExtent, -halfExtent, -halfExtent);
    glVertex3f(halfExtent, -halfExtent, -halfExtent);

    glVertex3f(halfExtent, -halfExtent, -halfExtent);
    glVertex3f(halfExtent, halfExtent, -halfExtent);

    glVertex3f(halfExtent, halfExtent, -halfExtent);
    glVertex3f(-halfExtent, halfExtent, -halfExtent);

    glVertex3f(-halfExtent, halfExtent, -halfExtent);
    glVertex3f(-halfExtent, -halfExtent, -halfExtent);

    // +Z square.
    glVertex3f(-halfExtent, -halfExtent, halfExtent);
    glVertex3f(halfExtent, -halfExtent, halfExtent);

    glVertex3f(halfExtent, -halfExtent, halfExtent);
    glVertex3f(halfExtent, halfExtent, halfExtent);

    glVertex3f(halfExtent, halfExtent, halfExtent);
    glVertex3f(-halfExtent, halfExtent, halfExtent);

    glVertex3f(-halfExtent, halfExtent, halfExtent);
    glVertex3f(-halfExtent, -halfExtent, halfExtent);

    // Four depth edges.
    glVertex3f(-halfExtent, -halfExtent, -halfExtent);
    glVertex3f(-halfExtent, -halfExtent, halfExtent);

    glVertex3f(halfExtent, -halfExtent, -halfExtent);
    glVertex3f(halfExtent, -halfExtent, halfExtent);

    glVertex3f(halfExtent, halfExtent, -halfExtent);
    glVertex3f(halfExtent, halfExtent, halfExtent);

    glVertex3f(-halfExtent, halfExtent, -halfExtent);
    glVertex3f(-halfExtent, halfExtent, halfExtent);

    glEnd();

    glLineWidth(1.0f);
}

void EuclidRenderer::drawVolumeBoundaryContactPatches(
    int volumeDim,
    const vector<unsigned char>& boundaryMask,
    unsigned int boundaryFaceStride) {

    if (volumeDim <= 0 ||
        boundaryFaceStride == 0 ||
        boundaryMask.empty()) {

        return;
    }

    constexpr unsigned int kFaceCount = 6;
    const size_t requiredEntries =
        static_cast<size_t>(boundaryFaceStride) *
        static_cast<size_t>(kFaceCount);

    if (boundaryMask.size() < requiredEntries) return;

    const unsigned int patchesPerFace =
        static_cast<unsigned int>(volumeDim) *
        static_cast<unsigned int>(volumeDim);

    if (boundaryFaceStride < patchesPerFace) return;


    const float halfExtent =
        0.5f * static_cast<float>(volumeDim);

    const float patchStep =
        (2.0f * halfExtent) / static_cast<float>(volumeDim);

    // Move the alarm wire a tiny distance outward from the
    // base cage so the cyan and orange lines do not compete.
    const float wallOffset = 0.025f;

    const float negativeWall = -halfExtent - wallOffset;
    const float positiveWall = halfExtent + wallOffset;

    glLineWidth(2.25f);
    glColor4f(1.0f, 0.24f, 0.0f, 0.96f);
    glBegin(GL_LINES);

    for (unsigned int face = 0; face < kFaceCount; face++) {

        const size_t faceBase =
            static_cast<size_t>(face) *
            static_cast<size_t>(boundaryFaceStride);

        for (unsigned int localPatch = 0; localPatch < patchesPerFace; localPatch++) {
            if (boundaryMask[faceBase + localPatch] == 0) continue;

            const unsigned int u =
                localPatch %
                static_cast<unsigned int>(volumeDim);

            const unsigned int v =
                localPatch /
                static_cast<unsigned int>(volumeDim);

            const float u0 = -halfExtent + static_cast<float>(u) * patchStep;
            const float u1 = u0 + patchStep;
            const float v0 = -halfExtent + static_cast<float>(v) * patchStep;

            const float v1 = v0 + patchStep;

            vec3 a;
            vec3 b;
            vec3 c;
            vec3 d;

            switch (face) {

                // -------------------------------------------------
                // -X / +X:
                //
                //     u = Y
                //     v = Z
                // -------------------------------------------------
            case 0:
                a = vec3(negativeWall, u0, v0);
                b = vec3(negativeWall, u1, v0);
                c = vec3(negativeWall, u1, v1);
                d = vec3(negativeWall, u0, v1);

                break;

            case 1:
                a = vec3(positiveWall, u0, v0);
                b = vec3(positiveWall, u1, v0);
                c = vec3(positiveWall, u1, v1);
                d = vec3(positiveWall, u0, v1);

                break;

                // -------------------------------------------------
                // -Y / +Y:
                //
                //     u = X
                //     v = Z
                // -------------------------------------------------
            case 2:
                a = vec3(u0, negativeWall, v0);
                b = vec3(u1, negativeWall, v0);
                c = vec3(u1, negativeWall, v1);
                d = vec3(u0, negativeWall, v1);

                break;

            case 3:
                a = vec3(u0, positiveWall, v0);
                b = vec3(u1, positiveWall, v0);
                c = vec3(u1, positiveWall, v1);
                d = vec3(u0, positiveWall, v1);

                break;

                // -------------------------------------------------
                // -Z / +Z:
                //
                //     u = X
                //     v = Y
                // -------------------------------------------------
            default:
            case 4:
                a = vec3(u0, v0, negativeWall);
                b = vec3(u1, v0, negativeWall);
                c = vec3(u1, v1, negativeWall);
                d = vec3(u0, v1, negativeWall);

                break;

            case 5:
                a = vec3(u0, v0, positiveWall);
                b = vec3(u1, v0, positiveWall);
                c = vec3(u1, v1, positiveWall);
                d = vec3(u0, v1, positiveWall);

                break;
            }

            // Square edge A -> B.
            glVertex3f(a.x, a.y, a.z);
            glVertex3f(b.x, b.y, b.z);


            // B -> C.
            glVertex3f(b.x, b.y, b.z);
            glVertex3f(c.x, c.y, c.z);


            // C -> D.
            glVertex3f(c.x, c.y, c.z);
            glVertex3f(d.x, d.y, d.z);

            // D -> A.
            glVertex3f(d.x, d.y, d.z);
            glVertex3f(a.x, a.y, a.z);
        }
    }

    glEnd();

    glLineWidth(1.0f);
}

void EuclidRenderer::drawVolumeOffsetMarkers(
    int volumeDim,
    VolumeOffsetAxis offsetAxis,
    float normalizedOffsetX,
    float normalizedOffsetY,
    float normalizedOffsetZ) {

    if (volumeDim <= 0) return;

    const float epsilon = 0.000001f;
    const bool hasOffset =
        fabsf(normalizedOffsetX) > epsilon ||
        fabsf(normalizedOffsetY) > epsilon ||
        fabsf(normalizedOffsetZ) > epsilon;

    if (!hasOffset) return;


    const float halfExtent = 0.5f * static_cast<float>(volumeDim);
    const vec3 offsetCenter(
        normalizedOffsetX * halfExtent,
        normalizedOffsetY * halfExtent,
        normalizedOffsetZ * halfExtent
    );

    vec4 markerColor(1.0f, 0.25f, 0.65f, 1.0f);

    switch (offsetAxis) {

    case VOLUME_OFFSET_AXIS_Y:
        // Selected Y vector: dark green.
        markerColor =
            vec4(0.0f, 0.58f, 0.18f, 1.0f);
        break;

    case VOLUME_OFFSET_AXIS_Z:
        // Selected Z vector: cyan.
        markerColor =
            vec4(0.0f, 1.0f, 1.0f, 1.0f);
        break;

    default:
    case VOLUME_OFFSET_AXIS_X:
        // Selected X vector: pink.
        markerColor =
            vec4(1.0f, 0.25f, 0.65f, 1.0f);
        break;
    }

    // ---------------------------------------------------------
    // Displacement segment.
    // ---------------------------------------------------------
    glLineWidth(2.5f);

    glColor4f(
        markerColor.r,
        markerColor.g,
        markerColor.b,
        0.72f
    );

    glBegin(GL_LINES);
    glVertex3f(0.0f, 0.0f, 0.0f);
    glVertex3f(
        offsetCenter.x,
        offsetCenter.y,
        offsetCenter.z
    );

    glEnd();

    // ---------------------------------------------------------
    // Original center: white.
    // Offset center: selected-vector color.
    // ---------------------------------------------------------
    glPointSize(11.0f);
    glBegin(GL_POINTS);
    glColor4f(1.0f, 1.0f, 1.0f, 1.0f);
    glVertex3f(0.0f, 0.0f, 0.0f);

    glColor4f(
        markerColor.r,
        markerColor.g,
        markerColor.b,
        markerColor.a
    );

    glVertex3f(
        offsetCenter.x,
        offsetCenter.y,
        offsetCenter.z
    );

    glEnd();

    glPointSize(1.0f);
    glLineWidth(1.0f);
}

void EuclidRenderer::drawXYWorkplane(
    int slice,
    bool hoverValid,
    float hoverX,
    float hoverY) {
    const float s = -m_workspaceGrid.origin();
    const float z = workplaneZ(slice);

    glUseProgram(0);
    glDisable(GL_TEXTURE_2D);

    glEnable(GL_DEPTH_TEST);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);

    // The scanner plane should not write into the depth buffer.
    // Otherwise it can accidentally occlude the particle/axes.
    glDepthMask(GL_FALSE);

    // Workplane outer border.
    glLineWidth(2.0f);
    glColor4f(0.82f, 0.90f, 1.0f, 0.75f);

    glBegin(GL_LINE_LOOP);
    glVertex3f(-s, -s, z);
    glVertex3f(s, -s, z);
    glVertex3f(s, s, z);
    glVertex3f(-s, s, z);
    glEnd();

    // The original 64-cell box shows 16 workplane divisions per half-axis.
    const int divisions = m_workspaceGrid.dimension / 4;
    const int majorEvery = m_workspaceGrid.majorEvery / 2;

    glLineWidth(1.0f);
    glBegin(GL_LINES);

    for (int i = -divisions; i <= divisions; i++) {
        const float t =
            static_cast<float>(i) / static_cast<float>(divisions);

        const float x = t * s;
        const float y = t * s;

        if ((i % majorEvery) == 0) {
            glColor4f(0.75f, 0.85f, 1.0f, 0.45f);
        }
        else {
            glColor4f(0.55f, 0.65f, 0.90f, 0.20f);
        }

        // Lines parallel to Y.
        glVertex3f(x, -s, z);
        glVertex3f(x, s, z);

        // Lines parallel to X.
        glVertex3f(-s, y, z);
        glVertex3f(s, y, z);
    }

    glEnd();

    // Center cross on the active plane.
    glLineWidth(1.5f);
    glColor4f(0.90f, 0.95f, 1.0f, 0.55f);

    glBegin(GL_LINES);
    glVertex3f(-s, 0.0f, z);
    glVertex3f(s, 0.0f, z);

    glVertex3f(0.0f, -s, z);
    glVertex3f(0.0f, s, z);
    glEnd();

    // Mouse hover crosshair on the workplane.
    if (hoverValid) {
        const float h = 0.08f;

        glLineWidth(2.0f);
        glColor4f(1.0f, 1.0f, 0.15f, 0.95f);

        glBegin(GL_LINES);
        glVertex3f(hoverX - h, hoverY, z + 0.01f);
        glVertex3f(hoverX + h, hoverY, z + 0.01f);

        glVertex3f(hoverX, hoverY - h, z + 0.01f);
        glVertex3f(hoverX, hoverY + h, z + 0.01f);
        glEnd();
    }

    glDepthMask(GL_TRUE);
    glDisable(GL_BLEND);
    glLineWidth(1.0f);
}

void EuclidRenderer::drawMarchingCubesVoxelGridWire(
    int volumeDim,
    int majorEvery,
    float halfExtent) {
    if (volumeDim <= 0) return;

    const float s = halfExtent;

    if (majorEvery <= 0) {
        majorEvery = 16;
    }

    glDepthMask(GL_FALSE);

    glLineWidth(1.0f);
    glColor4f(0.75f, 0.75f, 1.0f, 0.07f);

    const float step =
        (2.0f * s) / static_cast<float>(volumeDim);

    glBegin(GL_LINES);

    // Draw major XY sheets along Z.
    for (int z = 0; z <= volumeDim; z += majorEvery) {
        const float zz = -s + z * step;

        for (int y = 0; y <= volumeDim; y += majorEvery) {
            const float yy = -s + y * step;
            glVertex3f(-s, yy, zz);
            glVertex3f(s, yy, zz);
        }

        for (int x = 0; x <= volumeDim; x += majorEvery) {
            const float xx = -s + x * step;
            glVertex3f(xx, -s, zz);
            glVertex3f(xx, s, zz);
        }
    }

    // Draw vertical Z lines.
    for (int x = 0; x <= volumeDim; x += majorEvery) {
        const float xx = -s + x * step;

        for (int y = 0; y <= volumeDim; y += majorEvery) {
            const float yy = -s + y * step;

            glVertex3f(xx, yy, -s);
            glVertex3f(xx, yy, s);
        }
    }

    glEnd();

    // Draw a clearer outer volume cube boundary.
    glLineWidth(1.6f);
    glColor4f(1.0f, 1.0f, 1.0f, 0.32f);

    glBegin(GL_LINES);

    // bottom square
    glVertex3f(-s, -s, -s); glVertex3f(s, -s, -s);
    glVertex3f(s, -s, -s);  glVertex3f(s, -s, s);
    glVertex3f(s, -s, s);   glVertex3f(-s, -s, s);
    glVertex3f(-s, -s, s);  glVertex3f(-s, -s, -s);

    // top square
    glVertex3f(-s, s, -s); glVertex3f(s, s, -s);
    glVertex3f(s, s, -s);  glVertex3f(s, s, s);
    glVertex3f(s, s, s);   glVertex3f(-s, s, s);
    glVertex3f(-s, s, s);  glVertex3f(-s, s, -s);

    // verticals
    glVertex3f(-s, -s, -s); glVertex3f(-s, s, -s);
    glVertex3f(s, -s, -s);  glVertex3f(s, s, -s);
    glVertex3f(s, -s, s);   glVertex3f(s, s, s);
    glVertex3f(-s, -s, s);  glVertex3f(-s, s, s);

    glEnd();

    glLineWidth(1.0f);
    glDepthMask(GL_TRUE);
}

void EuclidRenderer::displayVolumeTexture() {
    if (!m_tex) return;

    // ---------------------------------------------------------
    // Volume PBO already contains the final framebuffer color.
    //
    // Empty-space pixels intentionally carry alpha = 0 while
    // retaining the GOLD volumetric background RGB.
    //
    // Therefore this pass must overwrite the framebuffer,
    // not alpha-blend against the host clear color.
    // ---------------------------------------------------------
    const GLboolean blendWasEnabled = glIsEnabled(GL_BLEND);
    glDisable(GL_BLEND);


    glMatrixMode(GL_PROJECTION);
    glPushMatrix();
    glLoadIdentity();
    gluOrtho2D(0.0, m_window_w, m_window_h, 0.0);

    glMatrixMode(GL_MODELVIEW);
    glPushMatrix();
    glLoadIdentity();

    glDisable(GL_DEPTH_TEST);
    glUseProgram(0);

    if (m_pbo) {
        glBindBuffer(GL_PIXEL_UNPACK_BUFFER, m_pbo);
    }

    glBindTexture(GL_TEXTURE_2D, m_tex);

    glTexImage2D(
        GL_TEXTURE_2D,
        0,
        GL_RGBA,
        m_window_w,
        m_window_h,
        0,
        GL_RGBA,
        GL_UNSIGNED_BYTE,
        nullptr
    );

    glEnable(GL_TEXTURE_2D);

    // Overlay colors persist across frames. Do not tint the raycast texture.
    glPushAttrib(GL_CURRENT_BIT);
    glColor4f(1, 1, 1, 1);
    glBegin(GL_QUADS);
    glTexCoord2f(0.0f, 0.0f);
    glVertex2f(0.0f, 0.0f);

    glTexCoord2f(0.0f, 1.0f);
    glVertex2f(0.0f, static_cast<float>(m_window_h));

    glTexCoord2f(1.0f, 1.0f);
    glVertex2f(static_cast<float>(m_window_w), static_cast<float>(m_window_h));

    glTexCoord2f(1.0f, 0.0f);
    glVertex2f(static_cast<float>(m_window_w), 0.0f);
    glEnd();
    glPopAttrib();

    glDisable(GL_TEXTURE_2D);

    glBindTexture(GL_TEXTURE_2D, 0);

    if (m_pbo) {
        glBindBuffer(GL_PIXEL_UNPACK_BUFFER, 0);
    }

    glMatrixMode(GL_MODELVIEW);
    glPopMatrix();

    glMatrixMode(GL_PROJECTION);
    glPopMatrix();

    glMatrixMode(GL_MODELVIEW);

    glEnable(GL_DEPTH_TEST);

    if (blendWasEnabled) glEnable(GL_BLEND);
    else glDisable(GL_BLEND);
}

bool EuclidRenderer::loadParticleMeshOBJ(const char* filename) {
    if (!filename || filename[0] == '\0') {
        clearParticleMeshOBJ();
        return false;
    }

    if (m_particleMesh.loaded && m_particleMesh.path == filename) {
        return true;
    }

    // The production importer preserves the complete OBJ tuple identity and
    // material ranges. Keep the legacy parser below only as a compatibility
    // fallback for malformed historical workspace files.
    {
        const filesystem::path objectPath(filename);
        filesystem::path assetRoot = objectPath.parent_path();
        if (assetRoot.filename() == "geometry") assetRoot = assetRoot.parent_path();
        vitru::StaticParticleAsset imported;
        vitru::ObjImportReport importReport;
        if (vitru::importObjStaticParticle(objectPath, assetRoot, imported, importReport)) {
            for (vitru::TextureResource& texture : imported.textures) {
                if (texture.type != vitru::TextureType::Texture2D || texture.sourcePath.empty()) continue;
                vitru::ImageRGBA8 image;
                string imageError;
                if (vitru::loadPngImage(texture.sourcePath, image, &imageError, true)) {
                    texture.width = image.width;
                    texture.height = image.height;
                    texture.channels = 4u;
                    texture.pixels = move(image.pixels);
                    texture.loaded = true;
                    texture.valid = true;
                }
            }
            if (loadParticleStaticAsset(imported)) {
                m_particleMesh.path = filename;
                return true;
            }
        }
    }

    ifstream in(filename);

    if (!in.is_open()) {
        clearParticleMeshOBJ();
        printf("[EuclidRenderer3D] Mesh OBJ unavailable: %s\n", filename);
        return false;
    }

    vector<vec3> sourceVerts;
    vector<vec3> sourceNorms;

    vector<vec3> outVerts;
    vector<vec3> outNorms;

    string line;

    while (getline(in, line)) {
        if (line.empty()) continue;

        istringstream ss(line);
        string tag;
        ss >> tag;

        if (tag == "v") {
            float x = 0.0f;
            float y = 0.0f;
            float z = 0.0f;

            if (!(ss >> x >> y >> z))
                continue;

            sourceVerts.push_back(vec3(x, y, z));
        }
        else if (tag == "vn") {
            float x = 0.0f;
            float y = 0.0f;
            float z = 0.0f;

            if (!(ss >> x >> y >> z))
                continue;

            vec3 normal(x, y, z);
            const float lengthSquared = dot(normal, normal);
            if (lengthSquared > 1.0e-12f) {
                normal /= sqrtf(lengthSquared);
            }
            else {
                normal = vec3(0.0f);
            }

            sourceNorms.push_back(normal);
        }
        else if (tag == "f") {
            string tok[3];
            if (!(ss >> tok[0] >> tok[1] >> tok[2]))
                continue;

            vec3 triangleVerts[3];
            vec3 triangleNorms[3];

            bool triangleValid = true;

            for (int i = 0; i < 3; i++) {
                int vIdx = 0;
                int nIdx = 0;

                parseOBJFaceToken(tok[i], vIdx, nIdx);

                if (vIdx <= 0 || vIdx > static_cast<int>(sourceVerts.size())) {
                    triangleValid = false;
                    break;
                }

                triangleVerts[i] = sourceVerts[static_cast<size_t>(vIdx - 1)];

                if (nIdx > 0 && nIdx <= static_cast<int>(sourceNorms.size())) {
                    triangleNorms[i] = sourceNorms[static_cast<size_t>(nIdx - 1)];
                }
                else {
                    triangleNorms[i] = vec3(0.0f);
                }
            }

            if (!triangleValid)
                continue;

            vec3 faceNormal = cross(
                triangleVerts[1] - triangleVerts[0],
                triangleVerts[2] - triangleVerts[0]
            );

            const float faceLengthSquared = dot(faceNormal, faceNormal);
            if (faceLengthSquared > 1.0e-12f) {
                faceNormal /= sqrtf(faceLengthSquared);
            }
            else {
                faceNormal = vec3(0.0f, 1.0f, 0.0f);
            }

            for (int i = 0; i < 3; i++) {
                vec3 normal = triangleNorms[i];
                const float normalLengthSquared = dot(normal, normal);

                if (normalLengthSquared > 1.0e-12f) {
                    normal /= sqrtf(normalLengthSquared);
                }
                else {
                    normal = faceNormal;
                }
                outVerts.push_back(triangleVerts[i]);

                outNorms.push_back(normal);
            }
        }
    }

    in.close();

    if (outVerts.empty() ||
        outVerts.size() != outNorms.size() ||
        (outVerts.size() % 3u) != 0u) {

        printf("[EuclidRenderer] Mesh OBJ load failed: "
            "no valid triangle stream in %s\n",
            filename
        );

        return false;
    }

    // Parsing succeeded. The old mesh can now be safely replaced.
    clearParticleMeshOBJ();

    m_particleMesh.vertices = move(outVerts);
    m_particleMesh.normals = move(outNorms);

    computeParticleMeshBounds(m_particleMesh);

    if (!uploadParticleMeshVBO(m_particleMesh)) {
        printf(
            "[EuclidRenderer] Mesh OBJ load failed: "
            "GPU upload failed for %s\n",
            filename
        );

        clearParticleMeshOBJ();
        return false;
    }

    m_particleMesh.path = filename;

    m_particleMesh.loaded = true;

    printf(
        "[EuclidRenderer] Loaded particle mesh OBJ: "
        "%s vertices=%d triangles=%d "
        "maxExtent=%.6f\n",
        filename,
        static_cast<int>(
            m_particleMesh.vertexCount
            ),
        static_cast<int>(
            m_particleMesh.vertexCount / 3
            ),
        m_particleMesh.maxExtent
    );

    return true;
}

bool EuclidRenderer::loadParticleStaticAsset(
    const vitru::StaticParticleAsset& asset) {
    return uploadStaticMesh(asset, m_particleMesh);
}

bool EuclidRenderer::uploadStaticMesh(
    const vitru::StaticParticleAsset& asset, ParticleMesh& mesh) {

    if (asset.mesh.empty() ||
        asset.mesh.normals.size() != asset.mesh.positions.size()) {
        printf("[EuclidRenderer] Static particle load failed: invalid mesh.\n");
        return false;
    }

    vector<vec3> outVerts;
    vector<vec3> outNorms;
    vector<vec2> outUVs;
    outVerts.reserve(asset.mesh.indices.size());
    outNorms.reserve(asset.mesh.indices.size());
    outUVs.reserve(asset.mesh.indices.size());
    const bool hasUVs = asset.mesh.uvs.size() == asset.mesh.positions.size();

    for (uint32_t index : asset.mesh.indices) {
        if (index >= asset.mesh.positions.size()) {
            printf("[EuclidRenderer] Static particle load failed: invalid index.\n");
            return false;
        }
        const vitru::Vec3& p = asset.mesh.positions[index];
        const vitru::Vec3& n = asset.mesh.normals[index];
        outVerts.emplace_back(p.x, p.y, p.z);
        outNorms.emplace_back(n.x, n.y, n.z);
        if (hasUVs) {
            const vitru::Vec2& uv = asset.mesh.uvs[index];
            outUVs.emplace_back(uv.x, uv.y);
        }
        else {
            outUVs.emplace_back(0.0f);
        }
    }

    mesh.clear();
    mesh.vertices = move(outVerts);
    mesh.normals = move(outNorms);
    mesh.uvs = move(outUVs);
    mesh.materials = asset.materials;
    if (mesh.materials.empty()) mesh.materials.emplace_back();

    if (asset.submeshes.empty()) {
        mesh.ranges.push_back({
            0,
            static_cast<GLsizei>(asset.mesh.indices.size()),
            0u
            });
    }
    else {
        for (const vitru::SubMesh& submesh : asset.submeshes) {
            if (static_cast<size_t>(submesh.firstIndex) + submesh.indexCount > asset.mesh.indices.size() ||
                submesh.materialIndex >= mesh.materials.size()) continue;
            mesh.ranges.push_back({
                static_cast<GLint>(submesh.firstIndex),
                static_cast<GLsizei>(submesh.indexCount),
                submesh.materialIndex
                });
        }
    }

    computeParticleMeshBounds(mesh);
    if (!uploadParticleMeshVBO(mesh)) {
        mesh.clear();
        return false;
    }

    auto uploadTexture = [](GLuint& handle, const uint8_t* pixels,
        uint32_t width, uint32_t height, bool srgb) {
            glGenTextures(1, &handle);
            if (!handle) return false;
            glBindTexture(GL_TEXTURE_2D, handle);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);
            glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
            glTexImage2D(GL_TEXTURE_2D, 0, srgb ? GL_SRGB8_ALPHA8 : GL_RGBA8,
                static_cast<GLsizei>(width), static_cast<GLsizei>(height), 0,
                GL_RGBA, GL_UNSIGNED_BYTE, pixels);
            GLint actualWidth = 0;
            glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_WIDTH, &actualWidth);
            glBindTexture(GL_TEXTURE_2D, 0);
            if (actualWidth != static_cast<GLint>(width)) {
                glDeleteTextures(1, &handle);
                handle = 0;
                return false;
            }
            return true;
    };

    const uint8_t white[4]{ 255u, 255u, 255u, 255u };
    if (!uploadTexture(mesh.whiteTexture, white, 1u, 1u, true)) {
        mesh.clear();
        return false;
    }
    for (const vitru::TextureResource& texture : asset.textures) {
        if (texture.type != vitru::TextureType::Texture2D || !texture.loaded ||
            texture.channels != 4u || texture.width == 0u || texture.height == 0u ||
            texture.pixels.size() != static_cast<size_t>(texture.width) * texture.height * 4u) continue;

        GLuint handle = 0;

        if (uploadTexture(handle, texture.pixels.data(), texture.width, texture.height,
            texture.colorSpace == vitru::TextureColorSpace::SRGB)) {
            mesh.textures.push_back({ texture.id, handle });
        }
        else {
            mesh.clear();
            return false;
        }
    }

    mesh.loaded = true;
    printf("[EuclidRenderer] Loaded StaticParticleAsset: name=%s renderV=%d tris=%d ranges=%zu textures=%zu UV=%s\n",
        asset.name.c_str(), static_cast<int>(mesh.vertexCount),
        static_cast<int>(mesh.vertexCount / 3),
        mesh.ranges.size(), mesh.textures.size(),
        hasUVs ? "YES" : "NO");
    return true;
}

bool EuclidRenderer::particleIntersectsSlice(const ParticleProxy3D& p, int slice) const {
    const float z = workplaneZ(slice);
    const float sliceThickness = workplaneZ(1);
    return fabs(p.position.z - z) <= sliceThickness;
}

bool EuclidRenderer::checkShader(
    GLuint shader,
    const char* label) {
    GLint success = 0;
    glGetShaderiv(shader, GL_COMPILE_STATUS, &success);

    if (!success) {
        char log[512];
        glGetShaderInfoLog(shader, sizeof(log), nullptr, log);
        printf("%s shader compile failed:\n%s\n", label, log);
        return false;
    }

    return true;
}

// The caller has applied the same view yaw as the diagnostic cube. Keep the
// ring, marker and preview sphere together in workspace coordinates.
void EuclidRenderer::drawGlobalLightProxy(const vitru::GlobalIllumination& light) {
    GLint oldProgram = 0;
    GLfloat view[16];
    glGetFloatv(GL_MODELVIEW_MATRIX, view);
    glGetIntegerv(GL_CURRENT_PROGRAM, &oldProgram);
    glPushAttrib(GL_ALL_ATTRIB_BITS);
    glPushClientAttrib(GL_CLIENT_VERTEX_ARRAY_BIT);
    glUseProgram(0);
    glDisable(GL_LIGHTING);
    glDisable(GL_TEXTURE_2D);
    glDisable(GL_DEPTH_TEST);
    glDepthMask(GL_FALSE);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    glEnable(GL_LINE_SMOOTH);

    const float radius = 0.89f * getSimBoxSize();
    const vec3 direction = light.direction();
    const vec3 marker = radius * direction;
    const auto vertex = [](const vec3& p) { glVertex3fv(&p.x); };
    const auto ringColor = [&](const vec3& p) {
        // Fade the far arc to disambiguate front and back at grazing angles.
        const float z = view[2] * p.x + view[6] * p.y + view[10] * p.z;
        glColor4f(1.0f, 0.18f, 0.19f, 0.73f + 0.27f * z);
    };

    glLineWidth(1.5f);
    glColor4f(1.0f, 0.22f, 0.20f, 0.55f);
    glBegin(GL_LINES);
    glVertex3f(-radius, 0, 0);
    glVertex3f( radius, 0, 0);
    glEnd();

    glLineWidth(2.5f);
    glBegin(GL_LINE_LOOP);
    for (int i = 0; i < 240; ++i) {
        const vec3 p = light.pointOnRing(i * 1.5f);
        ringColor(p);
        vertex(radius * p);
    }
    glEnd();

    glLineWidth(1.5f);
    glBegin(GL_LINES);
    for (int i = 0; i < 360; i += 5) {
        const vec3 p = light.pointOnRing(static_cast<float>(i));
        const bool major = i % 45 == 0;
        const float length = major ? 0.055f : (i % 15 == 0 ? 0.031f : 0.015f);
        if (major) glColor4f(1.0f, 0.72f, 0.67f, 1.0f);
        else ringColor(p);
        vertex(radius * p);
        vertex(radius * (1.f - length) * p);
    }
    glEnd();

    glColor4f(1.0f, 0.54f, 0.48f, 1.f);
    glRasterPos3f(1.035f * radius, 0, 0);
    glutBitmapString(GLUT_BITMAP_HELVETICA_12, reinterpret_cast<const unsigned char*>("+X"));
    glRasterPos3f(-1.085f * radius, 0, 0);
    glutBitmapString(GLUT_BITMAP_HELVETICA_12, reinterpret_cast<const unsigned char*>("-X"));

    // A gold spoke ties the marker to the center. Use the actual particle
    // shader to preview the draft without changing any committed uniforms.
    glLineWidth(2.0f);
    glColor4f(1.0f, 0.80f, 0.28f, 0.9f);
    glBegin(GL_LINES);
    glVertex3f(0, 0, 0);
    vertex(marker);
    glEnd();
    glDepthFunc(GL_ALWAYS);
    const float center[4] = { 0, 0, 0, 1 };
    const float silver[4] = { 0.84f, 0.91f, 1.0f, 1.0f };
    drawParticleSphere(m_program0, center, 0.185f * radius, silver, false, direction);

    // Always expose the marker, even when it is behind the box.
    glDisable(GL_DEPTH_TEST);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    glPushMatrix();
    glTranslatef(marker.x, marker.y, marker.z);
    glColor4f(1.0f, 0.60f, 0.10f, 0.20f);
    glutSolidSphere(0.066f * radius, 24, 16);
    glColor4f(1.0f, 0.84f, 0.26f, 1.0f);
    glutSolidSphere(0.040f * radius, 24, 16);
    glPopMatrix();
    glPopClientAttrib();
    glPopAttrib();
    glUseProgram(static_cast<GLuint>(oldProgram));
}

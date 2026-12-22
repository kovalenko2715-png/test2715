// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#ifndef quaternion_h
#define quaternion_h

#include "Vector3.h"
#include "Matrix4.h"

namespace jasperengine { class Quaternion; }
jasperengine::Quaternion operator * (float fScalar, const jasperengine::Quaternion& rkQ);

namespace jasperengine {

    enum class RotationOrder{
        XYZ,
        XZY,
        YXZ,
        YZX,
        ZXY,
        ZYX
    };

    // A rotation. Four numbers are always (w, x, y, z), three are Euler angles in the default angle
    // unit (order ZYX); for another order use Quaternion.euler(x, y, z, order): in Lua
    // Quaternion(x, y, z, RotationOrder.YXZ) is (w, x, y, z), the order being a number (check --lua warns).
    // The (w, x, y, z) order of Lua and C++ stays on purpose (game scripts call it); scene files
    // write {x, y, z, w} by name and the MCP tools take [x, y, z, w] (docs/data-safety.md)
    class JASPERENGINE_API Quaternion {
    public:

        float w, x, y, z;

        static const Quaternion IDENTITY;

        // inline and trivially copyable, as Vector3 (S07 R25)
        Quaternion(): w(1), x(0), y(0), z(0) {}
        Quaternion (const Quaternion& rhs) = default;
        Quaternion( const float fW, const float fX, const float fY, const float fZ ): w(fW), x(fX), y(fY), z(fZ) {}
        explicit Quaternion( float* const r );
        Quaternion(const float xAngle, const float yAngle, const float zAngle);
        Quaternion(const float xAngle, const float yAngle, const float zAngle, const RotationOrder& order);
        Quaternion(const Vector3* akAxis);
        Quaternion(const Vector3& xaxis, const Vector3& yaxis, const Vector3& zaxis);
        Quaternion(const float angle, const Vector3& rkAxis);
        Quaternion(const Matrix3& kRot);
        Quaternion(const Matrix4& kRot);

        std::string toString() const;

        float operator [] ( const size_t i ) const;
        float& operator [] ( const size_t i );
        float* ptr();
        const float* ptr() const;

        Quaternion& operator = ( const Quaternion& rhs ) = default;
        bool operator == ( const Quaternion& rhs ) const;
        bool operator != ( const Quaternion& rhs ) const;
        bool equals(const Quaternion& rhs) const;

        Quaternion operator + ( const Quaternion& rhs ) const;
        Quaternion operator - ( const Quaternion& rhs ) const;
        Quaternion operator * ( float fScalar ) const;

        friend Quaternion (::operator *) (float fScalar, const Quaternion& rkQ);

        Quaternion operator * ( const Quaternion& rhs) const;
        Vector3 operator * (const Vector3& v) const;
        const Quaternion& operator + () const;
        Quaternion operator - () const;

        void swap(Quaternion& other);

        void fromEulerAngles(const float xAngle, const float yAngle, const float zAngle, const RotationOrder& order);
        void fromAxes (const Vector3* akAxis);
        void fromAxes (const Vector3& xaxis, const Vector3& yaxis, const Vector3& zaxis);
        Quaternion& fromRotationMatrix (const Matrix3& kRot);
        Quaternion& fromRotationMatrix (const Matrix4& kRot);
        Matrix4 getRotationMatrix() const;
        void fromAngle (const float angle);
        void fromAngleAxis (const float angle, const Vector3& rkAxis);

        Vector3 getEulerAngles(const RotationOrder& order) const;
        Vector3 xAxis(void) const;
        Vector3 yAxis(void) const;
        Vector3 zAxis(void) const;

        float dot (const Quaternion& rkQ) const;
        float norm () const;
        Quaternion inverse () const;
        Quaternion unitInverse () const;
        Quaternion exp () const;
        Quaternion log () const;

        static Quaternion slerp(float t, const Quaternion& q1, const Quaternion& q2);
        static Quaternion slerp(float t,const  Quaternion& q1, const Quaternion& q2, bool shortestPath);
        static Quaternion slerpExtraSpins (float fT, const Quaternion& rkP, const Quaternion& rkQ, int iExtraSpins);
        static Quaternion nlerp(float fT, const Quaternion& rkP, const Quaternion& rkQ);
        static Quaternion nlerp(float fT, const Quaternion& rkP, const Quaternion& rkQ, bool shortestPath);
        static Quaternion squad (float fT, const Quaternion& rkP, const Quaternion& rkA, const Quaternion& rkB, const Quaternion& rkQ);
        // +Z faces forward (cameras look down -Z)
        static Quaternion lookRotation(const Vector3& forward);
        static Quaternion lookRotation(const Vector3& forward, const Vector3& up);

        Quaternion& normalize(void);
        Quaternion normalized() const;
        float normalizeL(void);
        float getRoll() const;
        float getPitch() const;
        float getYaw() const;

    };
    
}

#endif /* quaternion_h */

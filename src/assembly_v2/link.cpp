#include <bendcore/assembly_v2/link.hpp>

namespace bendcore::assembly_v2 {

namespace {

// Q = R_r R_L R_rᵀ: the rotation of the link in the world frame.
Mat3 conjugated(const Mat3& Rr, const Mat3& RL) { return Rr * RL * Rr.transpose(); }

}  // namespace

Transform linkTarget(const Link& link, const Transform& seed, const Transform& reference) {
    const Transform ref = link.reference ? reference : Transform::identity();
    Transform t = ref * link.relative * ref.inverse() * seed;
    t.rotation.normalize();
    return t;
}

LinkEvaluation evaluateLink(const Link& link, const Transform& poseDependent, const Transform& poseSeed,
                            const Transform& poseReference) {
    LinkEvaluation out;
    out.jacobianDependent.setZero();
    out.jacobianSeed.setZero();
    out.jacobianReference.setZero();

    const bool hasRef = link.reference.has_value();
    const Mat3 Rr = hasRef ? poseReference.rotationMatrix() : Mat3::Identity();
    const Vec3 tr = hasRef ? poseReference.position : Vec3::Zero();
    const Mat3 RL = link.relative.rotationMatrix();
    const Vec3& tL = link.relative.position;
    const Mat3 Q = conjugated(Rr, RL);
    const Mat3 Rd = poseDependent.rotationMatrix();
    const Mat3 Rs = poseSeed.rotationMatrix();
    const Vec3 w = poseSeed.position - tr;
    const Vec3 tTarget = Q * w + Rr * tL + tr;
    const Vec3 ax = Vec3::UnitX(), ay = Vec3::UnitY();
    const Vec3 dx = Rd * ax, dy = Rd * ay;
    const Vec3 sx = Rs * ax, sy = Rs * ay;

    // Rows 0-2: position; rows 3-5: image of ex; rows 6-8: image of ey (as in the Rigid mate).
    out.residual.segment<3>(0) = poseDependent.position - tTarget;
    out.residual.segment<3>(3) = dx - Q * sx;
    out.residual.segment<3>(6) = dy - Q * sy;

    // Dependent: t += dt, R x += ω × (R x) = -skew(R x) ω.
    out.jacobianDependent.block<3, 3>(0, 0).setIdentity();
    out.jacobianDependent.block<3, 3>(3, 3) = -skew(dx);
    out.jacobianDependent.block<3, 3>(6, 3) = -skew(dy);

    // Seed: -Q dt; d(-Q R_s e) = Q skew(R_s e) ω.
    out.jacobianSeed.block<3, 3>(0, 0) = -Q;
    out.jacobianSeed.block<3, 3>(3, 3) = Q * skew(sx);
    out.jacobianSeed.block<3, 3>(6, 3) = Q * skew(sy);

    if (hasRef) {
        // t_target depends on t_r through Q (t_s - t_r) + t_r; Q depends on the rotation of the
        // reference: dQ v = -skew(Q v) ω + Q skew(v) ω.
        out.jacobianReference.block<3, 3>(0, 0) = Q - Mat3::Identity();
        out.jacobianReference.block<3, 3>(0, 3) = skew(Q * w) - Q * skew(w) + skew(Rr * tL);
        out.jacobianReference.block<3, 3>(3, 3) = skew(Q * sx) - Q * skew(sx);
        out.jacobianReference.block<3, 3>(6, 3) = skew(Q * sy) - Q * skew(sy);
    }
    return out;
}

}  // namespace bendcore::assembly_v2

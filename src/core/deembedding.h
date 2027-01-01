#pragma once
// De-embedding, matching networks, reference-impedance renormalization and through
// normalization for two-port VNA sweeps.
//
// Conventions shared by every function below:
//  * A SweepPoint is treated as a two-port whose ports are referenced to 50 ohm. Its S
//    parameters are ordered S11, S21, S12, S22 (the native order of the drivers).
//  * Two-ports use the ABCD (chain) matrix [A B; C D] mapping [V2; I2] to [V1; I1], with I2
//    defined as leaving port 2. A cascade A followed by B is A*B, so de-embedding a network
//    N at port 1 is N^-1 * M and at port 2 is M * N^-1.
//  * Every function returns a DeembeddingResult. On failure ok is false, data is empty and
//    error names the first offending frequency/point. A zero-length sweep is rejected except
//    for applyMatchingNetwork() when the network is disabled (a plain pass-through copy).
//  * Inputs are never modified.
#include "sweep.h"

#include <QString>
#include <QVector>

// Maxima of complex magnitudes, not dB. Cascade error compares H² with the projected
// fixture at stored frequencies. Interpolation error compares H(f)² with the linear chord
// between projected S samples at requested off-grid frequencies (a consistency check,
// not an independent measurement or an uncertainty bound).
struct TwoThruDiagnostics {
    double maxSymmetryError = 0.0;      // |S11 - S22|
    double maxReciprocityError = 0.0;   // |S21 - S12|
    double maxCascadeError = 0.0;
    double maxInterpolationError = 0.0;
    double maxStepHz = 0.0;
    double minHz = 0.0;
    double maxHz = 0.0;
    int interpolatedPoints = 0;         // singular fixture samples repaired from neighbours
};

struct DeembeddingResult {
    bool ok = false;
    QVector<SweepPoint> data;
    QString error;
    TwoThruDiagnostics twoThru;
};

// Order matches the integer values persisted in AppSettings::matchingComponents.
enum class MatchingComponentType {
    SeriesR = 0,
    SeriesL = 1,
    SeriesC = 2,
    ParallelR = 3,
    ParallelL = 4,
    ParallelC = 5,
};

struct MatchingComponent {
    MatchingComponentType type = MatchingComponentType::SeriesR;
    // Ohms for R, henries for L, farads for C. Must be finite; L and C must be positive,
    // parallel R must be positive, series R may be zero (an ideal jumper).
    double value = 0.0;
};

enum class MatchingChannels {
    Auto,            // legacy callers only: missing S21 or all-zero S21/S12/S22 means S11 only
    ReflectionOnly,  // S11
    Forward,         // S11 and S21
    TwoPort          // all four, even when every sample is zero
};

struct MatchingNetworkOptions {
    bool enabled = false;
    bool deembed = false;             // false = embed (add) the network, true = remove it
    int port = 1;                     // 1 or 2
    // List order runs from the selected VNA connector towards the DUT. In left-to-right
    // ABCD order port 1 is N*DUT; port 2 is DUT*reverse(N).
    QVector<MatchingComponent> components;
    MatchingChannels channels = MatchingChannels::Auto;
};

// 2x-thru de-embedding. measured2xThru is the measurement of two identical halves of a
// symmetric reciprocal fixture back-to-back:
//     measured2xThru = H * H,    data = H * DUT * H      (all in ABCD)
// H is recovered as the square root of the fixture ABCD matrix and DUT = H^-1 * data * H^-1.
// The measured fixture is projected onto the symmetric reciprocal subspace (S11/S22 and
// S12/S21 are averaged). Reject |S11-S22| > 0.05 or |S21-S12| > 5% of the larger transmission
// magnitude instead of silently absorbing large model errors. Both S21 and S12 must be
// non-zero at every fixture point; data that cannot be converted to ABCD (S21 zero) is
// rejected. Fixture points where the half network is singular (for example the exact
// quarter-wave point of a lossless fixture, where A+1 == 0) cannot be recovered from that
// point alone and require bracketing neighbours and a successful H² check. The fixture half
// is interpolated in dimensionless ABCD to the data frequencies. Extrapolation and ambiguous
// or inconsistent interpolation are rejected. As with any sampled sweep, whole phase turns
// between adjacent samples cannot be detected; capture a sufficiently dense grid.
// port1/port2 must be (1, 2) or (2, 1). The result is always returned in the native
// S11/S21/S12/S22 order; exchanging the ports does not reorder it.
DeembeddingResult applyTwoThru(const QVector<SweepPoint> &data,
                               const QVector<SweepPoint> &measured2xThru, int port1 = 1,
                               int port2 = 2);

// Full two-port fixture files, both in left-to-right (port 1 -> port 2) cascade order:
// measured = left * DUT * right. Each flip exchanges both ports of that file. An empty
// side is an ideal through; at least one side must be supplied. No symmetry or reciprocity
// is assumed. deembed=true recovers DUT; false generates measured. DUT transmission may
// vanish. Removal requires |S21| and |S12| > 1e-6 in each supplied fixture.
// Fixture frequencies must increase strictly and cover the data. Off-grid, reflections
// interpolate in the complex plane and transmissions in magnitude and shortest-arc phase
// (steps >=90 degrees rejected; unobserved whole turns cannot be detected). Callers must
// verify all four channels are present and referenced to the same impedance.
DeembeddingResult applyFixtureNetworks(const QVector<SweepPoint> &data,
                                       const QVector<SweepPoint> &left,
                                       const QVector<SweepPoint> &right, bool flipLeft = false,
                                       bool flipRight = false, bool deembed = true);

// Embed (or de-embed) a lumped series/parallel R-L-C matching network at one VNA port. The
// scattering cascade never divides by DUT transmission. Select channels explicitly whenever
// known: unmeasured fields are ignored and preserved, and port 2 requires a full two-port.
DeembeddingResult applyMatchingNetwork(const QVector<SweepPoint> &data,
                                       const MatchingNetworkOptions &options);

// Exact renormalization of a two-port from oldZ0 to newZ0 on both ports. Implemented with the
// power-wave reflection transformation
//     S' = (S + rho I) (I + rho S)^-1,  rho = (oldZ0 - newZ0) / (oldZ0 + newZ0)
// which is algebraically equivalent to S->Z->S but also works when the Z matrix is singular
// (an ideal through, for example). newZ0 and oldZ0 must be positive and finite.
DeembeddingResult renormalizeSweep(const QVector<SweepPoint> &data, double newZ0,
                                   double oldZ0 = 50.0);

// Divide S21 by the interpolated through's S21 and S12 by its S12 (independent complex
// divisions). S11 and S22 are left untouched. The through sweep must be non-empty, finite and
// strictly increasing in frequency, and must have non-zero S21 and S12 at every stored point.
// Interpolate in the complex plane; reject extrapolation, zero divisors and transmission
// phase steps >=90 degrees when interpolating. In forwardOnly mode just frequency and S21
// are validated and only S21 is corrected. Unmeasured fields (including NaNs) are preserved.
DeembeddingResult normalizeThrough(const QVector<SweepPoint> &data,
                                   const QVector<SweepPoint> &thru, bool forwardOnly = false);

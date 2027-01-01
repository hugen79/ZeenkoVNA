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

struct DeembeddingResult {
    bool ok = false;
    QVector<SweepPoint> data;
    QString error;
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

struct MatchingNetworkOptions {
    bool enabled = false;
    bool deembed = false;             // false = embed (add) the network, true = remove it
    int port = 1;                     // 1 or 2
    // Components are ordered from the port-1 side towards the port-2 side. When the network is
    // attached to port 1 the first entry is nearest the VNA connector; when it is attached to
    // port 2 the last entry is nearest the VNA connector (the network is mirrored), matching
    // the reference implementation's forward/reverse products.
    QVector<MatchingComponent> components;
};

// 2x-thru de-embedding. measured2xThru is the measurement of two identical halves of a
// symmetric reciprocal fixture back-to-back:
//     measured2xThru = H * H,    data = H * DUT * H      (all in ABCD)
// H is recovered as the square root of the fixture ABCD matrix and DUT = H^-1 * data * H^-1.
// The measured fixture is projected onto the symmetric reciprocal subspace (S11/S22 and
// S12/S21 are averaged) because the model assumes identical halves. Both S21 and S12 must be
// non-zero at every fixture point; data that cannot be converted to ABCD (S21 zero) is
// rejected. Fixture points where the half network is singular (for example the exact
// quarter-wave point of a lossless fixture, where A+1 == 0) cannot be recovered from that
// point alone and are filled by linear ABCD interpolation from their neighbours. The fixture
// half is interpolated linearly in ABCD to the data frequencies; data outside the fixture's
// frequency span is rejected.
// port1/port2 must be (1, 2) or (2, 1). The result is always returned in the native
// S11/S21/S12/S22 order; exchanging the ports does not reorder it.
DeembeddingResult applyTwoThru(const QVector<SweepPoint> &data,
                               const QVector<SweepPoint> &measured2xThru, int port1 = 1,
                               int port2 = 2);

// Embed (or de-embed) a lumped series/parallel R-L-C matching network at one VNA port. The
// two-port path uses exact ABCD cascades. A sweep with no transmission at all (S21 = S12 = 0
// and S22 = 0) is treated as a one-port measurement and is only supported at port 1; a
// one-port dataset at port 2 is rejected. A two-port with zero transmission (isolated ports)
// is handled by transforming only the selected port's reflection coefficient, which is exact
// because the ports are uncoupled.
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
// Data frequencies are linearly interpolated in the through sweep; frequencies outside the
// through's span, or an interpolated through value that is zero, are rejected.
DeembeddingResult normalizeThrough(const QVector<SweepPoint> &data,
                                   const QVector<SweepPoint> &thru);

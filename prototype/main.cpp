#include <algorithm>
#include <cmath>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

class CircuitNode {
private:
    std::string name_;
    double drawKw_;
    int priority_; // 1 = Critical (keep online), 2 = Standard, 3 = Deferrable
    bool online_;
    int minHoldHours_;
    int holdRemaining_;

public:
    CircuitNode(std::string name, double drawKw, int priority, int minHoldHours = 2)
        : name_(std::move(name)),
          drawKw_(drawKw),
          priority_(priority),
          online_(true),
          minHoldHours_(std::max(1, minHoldHours)),
          holdRemaining_(0) {}

    const std::string& name() const { return name_; }
    double drawKw() const { return online_ ? drawKw_ : 0.0; }
    double ratedKw() const { return drawKw_; }
    int priority() const { return priority_; }
    bool isOnline() const { return online_; }

    void shed(bool useHysteresis = true) {
        online_ = false;
        holdRemaining_ = useHysteresis ? minHoldHours_ : 0;
    }

    void tickHold() {
        if (!online_ && holdRemaining_ > 0) {
            --holdRemaining_;
        }
    }

    bool canRestore() const {
        return !online_ && holdRemaining_ == 0;
    }

    void restore() {
        online_ = true;
        holdRemaining_ = 0;
    }
};

// Models an AI/Compute cluster using CMOS DVFS: P = P_static + P_dyn * f^3 (since V ~ f)
class ComputeCluster {
private:
    std::string name_;
    double ratedDynamicKw_;
    double staticLeakageKw_;
    std::vector<double> pStates_;
    size_t stateIdx_;
    bool online_;

public:
    ComputeCluster(std::string name, double ratedDynamicKw, double staticLeakageKw)
        : name_(std::move(name)),
          ratedDynamicKw_(ratedDynamicKw),
          staticLeakageKw_(staticLeakageKw),
          pStates_{1.00, 0.85, 0.70, 0.55},
          stateIdx_(0),
          online_(true) {}

    const std::string& name() const { return name_; }
    bool isOnline() const { return online_; }
    double freqRatio() const { return online_ ? pStates_[stateIdx_] : 0.0; }
    double ratedKw() const { return staticLeakageKw_ + ratedDynamicKw_; }

    double currentKw() const {
        if (!online_) return 0.0;
        double f = pStates_[stateIdx_];
        return staticLeakageKw_ + ratedDynamicKw_ * (f * f * f);
    }

    void resetFullSpeed() {
        online_ = true;
        stateIdx_ = 0;
    }

    void hardTrip() {
        online_ = false;
    }

    bool throttleDown() {
        if (online_ && stateIdx_ + 1 < pStates_.size()) {
            ++stateIdx_;
            return true;
        }
        return false;
    }
};

class BatteryStorage {
private:
    double capacityKwh_;
    double socKwh_;
    double maxChargeKw_;
    double maxDischargeKw_;
    double chargeEff_;
    double dischargeEff_;
    double totalLossKwh_;

public:
    BatteryStorage(double capacityKwh,
                   double initialSocKwh,
                   double maxChargeKw,
                   double maxDischargeKw,
                   double chargeEff = 0.92,
                   double dischargeEff = 0.92)
        : capacityKwh_(capacityKwh),
          socKwh_(std::clamp(initialSocKwh, 0.0, capacityKwh)),
          maxChargeKw_(maxChargeKw),
          maxDischargeKw_(maxDischargeKw),
          chargeEff_(chargeEff),
          dischargeEff_(dischargeEff),
          totalLossKwh_(0.0) {}

    double socKwh() const { return socKwh_; }
    double capacityKwh() const { return capacityKwh_; }
    double totalLossKwh() const { return totalLossKwh_; }
    double socPercent() const {
        return capacityKwh_ > 0.0 ? (socKwh_ / capacityKwh_) * 100.0 : 0.0;
    }

    double maxAvailableDischargeKw(double dtHours) const {
        double deliverableFromSocKw = (socKwh_ * dischargeEff_) / dtHours;
        return std::min(maxDischargeKw_, deliverableFromSocKw);
    }

    double stepPowerKw(double netSurplusKw, double dtHours) {
        if (netSurplusKw >= 0.0) {
            double headroomKwh = std::max(0.0, capacityKwh_ - socKwh_);
            double maxGridChargeKw = headroomKwh / (dtHours * chargeEff_);
            double chargeKw = std::min({netSurplusKw, maxChargeKw_, maxGridChargeKw});
            double storedKwh = chargeKw * dtHours * chargeEff_;
            socKwh_ = std::min(capacityKwh_, socKwh_ + storedKwh);
            totalLossKwh_ += (chargeKw * dtHours) - storedKwh;
            return -chargeKw;
        } else {
            double deficitKw = -netSurplusKw;
            double dischargeKw = std::min(deficitKw, maxAvailableDischargeKw(dtHours));
            double drawnFromSocKwh = (dischargeKw * dtHours) / dischargeEff_;
            socKwh_ = std::max(0.0, socKwh_ - drawnFromSocKwh);
            totalLossKwh_ += drawnFromSocKwh - (dischargeKw * dtHours);
            return dischargeKw;
        }
    }
};

class SolarArray {
private:
    double peakKw_;

public:
    explicit SolarArray(double peakKw) : peakKw_(peakKw) {}

    double outputKw(int hour, double cloudFactor = 1.0, bool faultActive = false) const {
        if (faultActive || hour < 6 || hour > 18) return 0.0;
        constexpr double PI = 3.14159265358979323846;
        double phase = ((hour - 6) / 12.0) * PI;
        double curve = std::sin(phase);
        return peakKw_ * std::max(0.0, curve) * std::clamp(cloudFactor, 0.1, 1.0);
    }
};

struct HourSnapshot {
    int hour;
    double solarKw;
    double batteryKw;
    double batterySocPct;
    double cpuFreqPct;
    double requestedLoadKw;
    double servedLoadKw;
    double shedLoadKw;
    double p1ServedKw;
    double p2ServedKw;
    double p3ServedKw;
    double computeServedKw;
    int shedCount;
    bool faultActive;
};

struct BenchmarkMetrics {
    double servedKwh = 0.0;
    int computeUptimeHours = 0;
    int relaySwitches = 0;
};

class MicrogridController {
private:
    SolarArray solar_;
    BatteryStorage battery_;
    ComputeCluster cluster_;
    std::vector<CircuitNode> nodes_;
    bool smartMode_;
    int relaySwitches_;
    int computeUptimeHours_;

public:
    MicrogridController(SolarArray solar,
                        BatteryStorage battery,
                        ComputeCluster cluster,
                        bool smartMode = true)
        : solar_(solar),
          battery_(battery),
          cluster_(std::move(cluster)),
          smartMode_(smartMode),
          relaySwitches_(0),
          computeUptimeHours_(0) {}

    void addNode(const CircuitNode& node) { nodes_.push_back(node); }

    double totalRequestedLoadKw() const {
        double sum = cluster_.ratedKw();
        for (const auto& node : nodes_) sum += node.ratedKw();
        return sum;
    }

    double totalServedLoadKw() const {
        double sum = cluster_.currentKw();
        for (const auto& node : nodes_) sum += node.drawKw();
        return sum;
    }

    double servedByPriorityKw(int priority) const {
        double sum = 0.0;
        for (const auto& node : nodes_) {
            if (node.priority() == priority) sum += node.drawKw();
        }
        return sum;
    }

    BenchmarkMetrics getMetrics(const std::vector<HourSnapshot>& log, double dtHours = 1.0) const {
        BenchmarkMetrics m;
        for (const auto& s : log) m.servedKwh += s.servedLoadKw * dtHours;
        m.computeUptimeHours = computeUptimeHours_;
        m.relaySwitches = relaySwitches_;
        return m;
    }

    HourSnapshot stepHour(int hour, double cloudFactor = 1.0, bool faultActive = false, double dtHours = 1.0) {
        double solarKw = solar_.outputKw(hour, cloudFactor, faultActive);
        double requestedKw = totalRequestedLoadKw();

        std::vector<bool> prevStates;
        prevStates.reserve(nodes_.size());
        for (const auto& node : nodes_) prevStates.push_back(node.isOnline());

        cluster_.resetFullSpeed();
        for (auto& node : nodes_) {
            if (smartMode_) {
                node.tickHold();
                if (node.canRestore()) node.restore();
            } else {
                node.restore(); // Naive grid immediately re-closes relays every hour (chatter)
            }
        }

        double maxAvailableKw = solarKw + battery_.maxAvailableDischargeKw(dtHours);

        if (smartMode_) {
            // Smart Step 1: Gracefully throttle DVFS compute cluster first (P ~ f^3)
            while (totalServedLoadKw() > maxAvailableKw + 1e-6 && cluster_.throttleDown()) {
            }
        }

        // Shed lowest-priority circuits (P3 -> P2)
        for (int p = 3; p >= 2 && totalServedLoadKw() > maxAvailableKw + 1e-6; --p) {
            for (auto& node : nodes_) {
                if (node.priority() == p && node.isOnline()) {
                    node.shed(smartMode_);
                    if (totalServedLoadKw() <= maxAvailableKw + 1e-6) break;
                }
            }
        }

        // In Naive mode (no DVFS), if still over capacity, the compute cluster hard-trips offline
        if (!smartMode_ && totalServedLoadKw() > maxAvailableKw + 1e-6) {
            cluster_.hardTrip();
        }

        for (size_t i = 0; i < nodes_.size(); ++i) {
            if (nodes_[i].isOnline() != prevStates[i]) {
                ++relaySwitches_;
            }
        }
        if (cluster_.isOnline()) {
            ++computeUptimeHours_;
        }

        double actualServedKw = totalServedLoadKw();
        double actualNet = solarKw - actualServedKw;
        double batteryKw = battery_.stepPowerKw(actualNet, dtHours);

        int shedCount = 0;
        for (const auto& node : nodes_) {
            if (!node.isOnline()) ++shedCount;
        }

        return HourSnapshot{
            hour,
            solarKw,
            batteryKw,
            battery_.socPercent(),
            cluster_.freqRatio() * 100.0,
            requestedKw,
            actualServedKw,
            std::max(0.0, requestedKw - actualServedKw),
            servedByPriorityKw(1),
            servedByPriorityKw(2),
            servedByPriorityKw(3),
            cluster_.currentKw(),
            shedCount,
            faultActive};
    }

    void printChart(const std::vector<HourSnapshot>& log) const {
        std::cout << "\n=== 24-HOUR POWER-AWARE COMPUTE & MICROGRID TELEMETRY (1 char = 0.5 kW) ===\n";
        std::cout << "Hr | Solar | Batt kW | SoC% | CPU% | Shed | Load Bar (#=Served, .=Shed/DVFS)\n";
        std::cout << "---+-------+---------+------+------+------+-----------------------------------\n";
        for (const auto& s : log) {
            int servedBlocks = static_cast<int>(std::round(s.servedLoadKw / 0.5));
            int shedBlocks = static_cast<int>(std::round(s.shedLoadKw / 0.5));
            std::string bar(servedBlocks, '#');
            bar.append(shedBlocks, '.');

            std::cout << std::setw(2) << std::setfill('0') << s.hour << std::setfill(' ')
                      << " | " << std::setw(5) << std::fixed << std::setprecision(1) << s.solarKw
                      << " | " << std::setw(7) << std::showpos << std::setprecision(1) << s.batteryKw << std::noshowpos
                      << " | " << std::setw(3) << static_cast<int>(std::round(s.batterySocPct)) << "%"
                      << " | " << std::setw(3) << static_cast<int>(std::round(s.cpuFreqPct)) << "%"
                      << " | " << std::setw(4) << s.shedCount
                      << " | " << bar << (s.faultActive ? "  <!FAULT>" : "") << "\n";
        }
        std::cout << "===========================================================================\n";
    }

    void printSummary(const std::vector<HourSnapshot>& log,
                      const BenchmarkMetrics& naiveMetrics,
                      double dtHours = 1.0) const {
        double solarKwh = 0.0, servedKwh = 0.0, shedKwh = 0.0;
        double p1Kwh = 0.0, p2Kwh = 0.0, p3Kwh = 0.0, computeKwh = 0.0, avgCpuPct = 0.0;

        for (const auto& s : log) {
            solarKwh += s.solarKw * dtHours;
            servedKwh += s.servedLoadKw * dtHours;
            shedKwh += s.shedLoadKw * dtHours;
            p1Kwh += s.p1ServedKw * dtHours;
            p2Kwh += s.p2ServedKw * dtHours;
            p3Kwh += s.p3ServedKw * dtHours;
            computeKwh += s.computeServedKw * dtHours;
            avgCpuPct += s.cpuFreqPct;
        }
        if (!log.empty()) avgCpuPct /= static_cast<double>(log.size());

        std::cout << "\n=== 24-HOUR ENERGY & ARCHITECTURE SUMMARY ===\n"
                  << std::fixed << std::setprecision(2)
                  << " - Solar Generated:        " << solarKwh << " kWh\n"
                  << " - Total Load Served:      " << servedKwh << " kWh\n"
                  << "   * P1 Critical Served:   " << p1Kwh << " kWh\n"
                  << "   * DVFS Compute Cluster: " << computeKwh << " kWh (Avg Clock: "
                  << std::setprecision(1) << avgCpuPct << "%)\n"
                  << std::setprecision(2)
                  << "   * P2 Standard Served:   " << p2Kwh << " kWh\n"
                  << "   * P3 Deferrable:        " << p3Kwh << " kWh\n"
                  << " - Energy Shed / Throttled:" << shedKwh << " kWh\n"
                  << " - Battery Heat Loss (n):  " << battery_.totalLossKwh() << " kWh\n"
                  << " - Final Battery SoC:      " << battery_.socKwh() << " / "
                  << battery_.capacityKwh() << " kWh (" << std::setprecision(1)
                  << battery_.socPercent() << "%)\n"
                  << "--- A/B BENCHMARK: SMART CONTROLLER vs. NAIVE GRID ---\n"
                  << " - Compute Rack Uptime:    " << computeUptimeHours_ << "/24 hrs  (Naive: "
                  << naiveMetrics.computeUptimeHours << "/24 hrs)\n"
                  << " - Relay Switch Events:    " << relaySwitches_ << " toggles (Naive: "
                  << naiveMetrics.relaySwitches << " toggles)\n"
                  << " - Total Energy Served:    " << std::setprecision(1) << servedKwh
                  << " kWh  (Naive: " << naiveMetrics.servedKwh << " kWh)\n"
                  << "======================================================\n";
    }

    void exportHtmlDashboard(const std::vector<HourSnapshot>& log,
                             const BenchmarkMetrics& naiveMetrics,
                             const std::string& scenarioName,
                             const std::string& filename = "prototype/dashboard.html",
                             double dtHours = 1.0) const {
        std::ofstream out(filename);
        if (!out) {
            std::cerr << "[WARN] Could not write " << filename << "\n";
            return;
        }

        double solarKwh = 0.0, servedKwh = 0.0, p1Kwh = 0.0, avgCpuPct = 0.0;
        double maxKw = 18.0;
        for (const auto& s : log) {
            solarKwh += s.solarKw * dtHours;
            servedKwh += s.servedLoadKw * dtHours;
            p1Kwh += s.p1ServedKw * dtHours;
            avgCpuPct += s.cpuFreqPct;
            maxKw = std::max({maxKw, s.solarKw, s.requestedLoadKw, s.servedLoadKw});
        }
        if (!log.empty()) avgCpuPct /= static_cast<double>(log.size());
        maxKw = std::ceil(maxKw / 2.0) * 2.0;

        constexpr double W = 820.0;
        constexpr double H = 260.0;
        constexpr double padL = 52.0, padR = 20.0, padT = 20.0, padB = 34.0;
        const double plotW = W - padL - padR;
        const double plotH = H - padT - padB;

        auto xPos = [&](int hr) { return padL + (hr / 23.0) * plotW; };
        auto yKw = [&](double kw) { return padT + plotH - (kw / maxKw) * plotH; };
        auto yPct = [&](double pct) { return padT + plotH - (pct / 100.0) * plotH; };

        std::ostringstream solarPts, servedPts, reqPts, socPts, cpuPts, faultRects;
        solarPts << std::fixed << std::setprecision(1);
        servedPts << std::fixed << std::setprecision(1);
        reqPts << std::fixed << std::setprecision(1);
        socPts << std::fixed << std::setprecision(1);
        cpuPts << std::fixed << std::setprecision(1);
        faultRects << std::fixed << std::setprecision(1);

        double stepW = plotW / 23.0;
        for (const auto& s : log) {
            double x = xPos(s.hour);
            solarPts << x << "," << yKw(s.solarKw) << " ";
            servedPts << x << "," << yKw(s.servedLoadKw) << " ";
            reqPts << x << "," << yKw(s.requestedLoadKw) << " ";
            socPts << x << "," << yPct(s.batterySocPct) << " ";
            cpuPts << x << "," << yPct(s.cpuFreqPct) << " ";
            if (s.faultActive) {
                double rx = std::max(padL, x - stepW * 0.5);
                faultRects << "<rect x=\"" << rx << "\" y=\"" << padT
                           << "\" width=\"" << stepW << "\" height=\"" << plotH
                           << "\" fill=\"rgba(239,68,68,0.22)\" />\n";
            }
        }

        out << "<!DOCTYPE html>\n<html lang=\"en\">\n<head>\n<meta charset=\"UTF-8\">\n"
            << "<title>Microgrid & DVFS Telemetry Dashboard</title>\n"
            << "<style>\n"
            << "body{margin:0;padding:24px;background:#0b1120;color:#e2e8f0;font-family:system-ui,-apple-system,sans-serif;}\n"
            << ".wrap{max-width:920px;margin:0 auto;}\n"
            << "h1{margin:0 0 4px;font-size:24px;color:#f8fafc;}\n"
            << ".sub{color:#94a3b8;margin-bottom:18px;font-size:14px;}\n"
            << ".ab{display:grid;grid-template-columns:repeat(3,1fr);gap:12px;margin-bottom:18px;background:linear-gradient(135deg,#0f172a,#1e1b4b);border:1px solid #312e81;border-radius:12px;padding:16px;}\n"
            << ".ab-title{grid-column:1/-1;font-size:12px;font-weight:700;text-transform:uppercase;letter-spacing:.06em;color:#a5b4fc;margin-bottom:2px;}\n"
            << ".ab-stat{background:rgba(15,23,42,0.75);border:1px solid #334155;border-radius:8px;padding:12px;}\n"
            << ".ab-label{font-size:11px;color:#94a3b8;text-transform:uppercase;}\n"
            << ".ab-val{font-size:20px;font-weight:700;color:#4ade80;margin-top:4px;}\n"
            << ".ab-vs{font-size:12px;color:#f87171;margin-top:2px;}\n"
            << ".grid{display:grid;grid-template-columns:repeat(auto-fit,minmax(140px,1fr));gap:12px;margin-bottom:18px;}\n"
            << ".card{background:#111827;border:1px solid #1f2937;border-radius:10px;padding:14px;}\n"
            << ".label{font-size:11px;color:#94a3b8;text-transform:uppercase;letter-spacing:.04em;}\n"
            << ".val{font-size:20px;font-weight:700;margin-top:4px;color:#38bdf8;}\n"
            << ".panel{background:#111827;border:1px solid #1f2937;border-radius:12px;padding:16px;margin-bottom:18px;}\n"
            << ".panel h2{margin:0 0 10px;font-size:16px;color:#f1f5f9;display:flex;justify-content:space-between;align-items:center;}\n"
            << ".legend{font-size:12px;font-weight:500;display:flex;gap:14px;flex-wrap:wrap;}\n"
            << ".dot{display:inline-block;width:10px;height:10px;border-radius:50%;margin-right:5px;}\n"
            << "svg{width:100%;height:auto;display:block;}\n"
            << "</style>\n</head>\n<body>\n<div class=\"wrap\">\n"
            << "<h1>Microgrid Load Balancer &amp; DVFS Telemetry</h1>\n"
            << "<div class=\"sub\">Scenario: <strong>" << scenarioName
            << "</strong> &bull; C++20 Simulation &bull; CMOS DVFS (P &prop; f&sup3;) &bull; BESS &eta;=92%</div>\n";

        // A/B Comparison Banner
        out << "<div class=\"ab\">\n"
            << "<div class=\"ab-title\">A/B Benchmark: Smart Controller (DVFS + Hysteresis) vs. Naive Grid</div>\n"
            << "<div class=\"ab-stat\"><div class=\"ab-label\">Compute Rack Uptime</div>"
            << "<div class=\"ab-val\">" << computeUptimeHours_ << " / 24 hrs</div>"
            << "<div class=\"ab-vs\">Naive Grid: " << naiveMetrics.computeUptimeHours << " / 24 hrs</div></div>\n"
            << "<div class=\"ab-stat\"><div class=\"ab-label\">Relay Switch Events (Chatter)</div>"
            << "<div class=\"ab-val\">" << relaySwitches_ << " toggles</div>"
            << "<div class=\"ab-vs\">Naive Grid: " << naiveMetrics.relaySwitches << " toggles</div></div>\n"
            << "<div class=\"ab-stat\"><div class=\"ab-label\">Total Energy Served</div>"
            << "<div class=\"ab-val\">" << std::fixed << std::setprecision(1) << servedKwh << " kWh</div>"
            << "<div class=\"ab-vs\">Naive Grid: " << naiveMetrics.servedKwh << " kWh</div></div>\n"
            << "</div>\n";

        // KPI Cards
        out << "<div class=\"grid\">\n"
            << "<div class=\"card\"><div class=\"label\">Solar Generated</div><div class=\"val\" style=\"color:#facc15\">"
            << std::fixed << std::setprecision(1) << solarKwh << " kWh</div></div>\n"
            << "<div class=\"card\"><div class=\"label\">P1 Critical</div><div class=\"val\" style=\"color:#4ade80\">"
            << p1Kwh << " kWh</div></div>\n"
            << "<div class=\"card\"><div class=\"label\">Avg CPU Clock</div><div class=\"val\" style=\"color:#c084fc\">"
            << avgCpuPct << "%</div></div>\n"
            << "<div class=\"card\"><div class=\"label\">Battery Heat Loss</div><div class=\"val\" style=\"color:#fb923c\">"
            << battery_.totalLossKwh() << " kWh</div></div>\n"
            << "<div class=\"card\"><div class=\"label\">Final Battery SoC</div><div class=\"val\" style=\"color:#34d399\">"
            << battery_.socPercent() << "%</div></div>\n"
            << "</div>\n";

        // Chart 1: Power Balance (kW)
        out << "<div class=\"panel\"><h2><span>24-Hour Power Balance (kW)</span>"
            << "<span class=\"legend\">"
            << "<span><i class=\"dot\" style=\"background:#facc15\"></i>Solar</span>"
            << "<span><i class=\"dot\" style=\"background:#38bdf8\"></i>Served Load</span>"
            << "<span><i class=\"dot\" style=\"background:#64748b\"></i>Requested</span>"
            << "<span><i class=\"dot\" style=\"background:#ef4444\"></i>Fault Zone</span>"
            << "</span></h2>\n"
            << "<svg viewBox=\"0 0 " << W << " " << H << "\">\n"
            << faultRects.str();

        for (int i = 0; i <= 4; ++i) {
            double val = (maxKw / 4.0) * i;
            double y = yKw(val);
            out << "<line x1=\"" << padL << "\" y1=\"" << y << "\" x2=\"" << (W - padR)
                << "\" y2=\"" << y << "\" stroke=\"#1e293b\" stroke-width=\"1\"/>\n"
                << "<text x=\"" << (padL - 8) << "\" y=\"" << (y + 4)
                << "\" fill=\"#94a3b8\" font-size=\"11\" text-anchor=\"end\">"
                << static_cast<int>(std::round(val)) << "kW</text>\n";
        }
        for (int hr = 0; hr <= 23; hr += 3) {
            double x = xPos(hr);
            out << "<text x=\"" << x << "\" y=\"" << (H - 10)
                << "\" fill=\"#94a3b8\" font-size=\"11\" text-anchor=\"middle\">"
                << std::setw(2) << std::setfill('0') << hr << ":00</text>\n";
        }
        out << "<polyline fill=\"none\" stroke=\"#64748b\" stroke-width=\"2\" stroke-dasharray=\"5,5\" points=\"" << reqPts.str() << "\"/>\n"
            << "<polyline fill=\"none\" stroke=\"#facc15\" stroke-width=\"3\" points=\"" << solarPts.str() << "\"/>\n"
            << "<polyline fill=\"none\" stroke=\"#38bdf8\" stroke-width=\"3\" points=\"" << servedPts.str() << "\"/>\n"
            << "</svg></div>\n";

        // Chart 2: Battery SoC & DVFS CPU Clock (%)
        out << "<div class=\"panel\"><h2><span>Battery State-of-Charge &amp; DVFS CPU Clock (%)</span>"
            << "<span class=\"legend\">"
            << "<span><i class=\"dot\" style=\"background:#34d399\"></i>Battery SoC %</span>"
            << "<span><i class=\"dot\" style=\"background:#c084fc\"></i>CPU Clock %</span>"
            << "</span></h2>\n"
            << "<svg viewBox=\"0 0 " << W << " " << H << "\">\n"
            << faultRects.str();

        for (int p = 0; p <= 100; p += 25) {
            double y = yPct(p);
            out << "<line x1=\"" << padL << "\" y1=\"" << y << "\" x2=\"" << (W - padR)
                << "\" y2=\"" << y << "\" stroke=\"#1e293b\" stroke-width=\"1\"/>\n"
                << "<text x=\"" << (padL - 8) << "\" y=\"" << (y + 4)
                << "\" fill=\"#94a3b8\" font-size=\"11\" text-anchor=\"end\">"
                << p << "%</text>\n";
        }
        for (int hr = 0; hr <= 23; hr += 3) {
            double x = xPos(hr);
            out << "<text x=\"" << x << "\" y=\"" << (H - 10)
                << "\" fill=\"#94a3b8\" font-size=\"11\" text-anchor=\"middle\">"
                << std::setw(2) << std::setfill('0') << hr << ":00</text>\n";
        }
        out << "<polyline fill=\"none\" stroke=\"#34d399\" stroke-width=\"3\" points=\"" << socPts.str() << "\"/>\n"
            << "<polyline fill=\"none\" stroke=\"#c084fc\" stroke-width=\"3\" points=\"" << cpuPts.str() << "\"/>\n"
            << "</svg></div>\n"
            << "</div>\n</body>\n</html>\n";

        std::cout << "[EXPORT] Visual dashboard saved to " << filename
                  << " (refresh Firefox to view)\n";
    }
};

void runSimulation(const SolarArray& solar,
                   const std::vector<CircuitNode>& configuredNodes,
                   double cloudFactor,
                   const std::string& scenarioName,
                   int faultStartHour = -1,
                   int faultDuration = 0) {
    // 1. Run Naive Baseline (no DVFS, no hysteresis)
    BatteryStorage naiveBatt(20.0, 8.0, 6.0, 6.0, 0.92, 0.92);
    ComputeCluster naiveCluster("AI/Compute Rack", 4.0, 0.5);
    MicrogridController naiveGrid(solar, naiveBatt, naiveCluster, false);
    for (const auto& n : configuredNodes) naiveGrid.addNode(n);

    std::vector<HourSnapshot> naiveLog;
    naiveLog.reserve(24);
    for (int h = 0; h < 24; ++h) {
        bool isFault = (faultStartHour >= 0 && h >= faultStartHour && h < faultStartHour + faultDuration);
        naiveLog.push_back(naiveGrid.stepHour(h, cloudFactor, isFault, 1.0));
    }
    BenchmarkMetrics naiveMetrics = naiveGrid.getMetrics(naiveLog, 1.0);

    // 2. Run Smart Controller (DVFS + hysteresis)
    BatteryStorage simBatt(20.0, 8.0, 6.0, 6.0, 0.92, 0.92);
    ComputeCluster simCluster("AI/Compute Rack", 4.0, 0.5);
    MicrogridController simGrid(solar, simBatt, simCluster, true);
    for (const auto& n : configuredNodes) simGrid.addNode(n);

    std::vector<HourSnapshot> log;
    log.reserve(24);
    for (int h = 0; h < 24; ++h) {
        bool isFault = (faultStartHour >= 0 && h >= faultStartHour && h < faultStartHour + faultDuration);
        log.push_back(simGrid.stepHour(h, cloudFactor, isFault, 1.0));
    }

    simGrid.printChart(log);
    simGrid.printSummary(log, naiveMetrics, 1.0);
    simGrid.exportHtmlDashboard(log, naiveMetrics, scenarioName);
}

int main() {
    SolarArray solar(14.0);
    std::vector<CircuitNode> configuredNodes = {
        CircuitNode("Critical Comms/Lab", 2.5, 1, 1),
        CircuitNode("Cold Storage", 2.0, 1, 1),
        CircuitNode("HVAC Zone A", 3.5, 2, 2),
        CircuitNode("EV Charger Bay", 4.0, 3, 2)
    };

    int choice = -1;
    while (choice != 0) {
        std::cout << "\n1) Run 24-Hour Sunny Day Simulation\n"
                  << "2) Run 24-Hour Cloudy / Stormy Day (0.45x solar)\n"
                  << "3) Trigger Live Fault / Inverter Trip Scenario\n"
                  << "4) Add Custom Circuit Load\n"
                  << "0) Exit\nChoice: ";
        if (!(std::cin >> choice)) break;

        if (choice == 1) {
            runSimulation(solar, configuredNodes, 1.0, "Sunny Day (Clear Sky)");
        } else if (choice == 2) {
            runSimulation(solar, configuredNodes, 0.45, "Cloudy / Stormy Day (0.45x Solar)");
        } else if (choice == 3) {
            int startHr = 12;
            int dur = 3;
            std::cout << "Fault start hour (0-23, e.g. 12 for noon): ";
            std::cin >> startHr;
            std::cout << "Fault duration in hours (e.g. 3): ";
            std::cin >> dur;
            std::string label = "Live Inverter Fault (" + std::to_string(startHr) + ":00 for " + std::to_string(dur) + "h)";
            runSimulation(solar, configuredNodes, 1.0, label, startHr, dur);
        } else if (choice == 4) {
            std::string name;
            double kw = 0.0;
            int prio = 3;
            int hold = 2;
            std::cout << "Circuit name (single word): ";
            std::cin >> name;
            std::cout << "Power draw (kW): ";
            std::cin >> kw;
            std::cout << "Priority (1=Critical, 2=Standard, 3=Deferrable): ";
            std::cin >> prio;
            std::cout << "Minimum shed hold hours: ";
            std::cin >> hold;
            configuredNodes.emplace_back(name, kw, prio, hold);
            std::cout << "Added " << name << " (" << kw << " kW, P" << prio
                      << ", hold " << hold << "h) to active microgrid.\n";
        }
    }
    return 0;
}

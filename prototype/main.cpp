#include <algorithm>
#include <cmath>
#include <iomanip>
#include <iostream>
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

    void shed() {
        online_ = false;
        holdRemaining_ = minHoldHours_;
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
    std::vector<double> pStates_; // Frequency ratios from 1.0 down to minimum
    size_t stateIdx_;

public:
    ComputeCluster(std::string name, double ratedDynamicKw, double staticLeakageKw)
        : name_(std::move(name)),
          ratedDynamicKw_(ratedDynamicKw),
          staticLeakageKw_(staticLeakageKw),
          pStates_{1.00, 0.85, 0.70, 0.55},
          stateIdx_(0) {}

    const std::string& name() const { return name_; }
    double freqRatio() const { return pStates_[stateIdx_]; }
    double ratedKw() const { return staticLeakageKw_ + ratedDynamicKw_; }

    double currentKw() const {
        double f = freqRatio();
        return staticLeakageKw_ + ratedDynamicKw_ * (f * f * f);
    }

    void resetFullSpeed() { stateIdx_ = 0; }

    bool throttleDown() {
        if (stateIdx_ + 1 < pStates_.size()) {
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

    // Positive return = kW delivered to microgrid; negative return = kW absorbed from surplus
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

    // Bell-shaped daylight curve from 06:00 to 18:00 (hour in [0, 23])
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
    double batteryKw; // + discharging, - charging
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

class MicrogridController {
private:
    SolarArray solar_;
    BatteryStorage battery_;
    ComputeCluster cluster_;
    std::vector<CircuitNode> nodes_;

public:
    MicrogridController(SolarArray solar, BatteryStorage battery, ComputeCluster cluster)
        : solar_(solar), battery_(battery), cluster_(std::move(cluster)) {}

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

    HourSnapshot stepHour(int hour, double cloudFactor = 1.0, bool faultActive = false, double dtHours = 1.0) {
        double solarKw = solar_.outputKw(hour, cloudFactor, faultActive);
        double requestedKw = totalRequestedLoadKw();

        // Start hour at full compute frequency and restore circuits whose hold timer expired
        cluster_.resetFullSpeed();
        for (auto& node : nodes_) {
            node.tickHold();
            if (node.canRestore()) {
                node.restore();
            }
        }

        double maxAvailableKw = solarKw + battery_.maxAvailableDischargeKw(dtHours);

        // Step 1: Gracefully throttle DVFS compute cluster first (P ~ f^3)
        while (totalServedLoadKw() > maxAvailableKw + 1e-6 && cluster_.throttleDown()) {
        }

        // Step 2: If still over capacity, shed lowest-priority circuits (P3 -> P2)
        for (int p = 3; p >= 2 && totalServedLoadKw() > maxAvailableKw + 1e-6; --p) {
            for (auto& node : nodes_) {
                if (node.priority() == p && node.isOnline()) {
                    node.shed();
                    if (totalServedLoadKw() <= maxAvailableKw + 1e-6) break;
                }
            }
        }

        // Single exact battery dispatch step using final served load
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

    void printSummary(const std::vector<HourSnapshot>& log, double dtHours = 1.0) const {
        double solarKwh = 0.0;
        double servedKwh = 0.0;
        double shedKwh = 0.0;
        double p1Kwh = 0.0;
        double p2Kwh = 0.0;
        double p3Kwh = 0.0;
        double computeKwh = 0.0;
        double avgCpuPct = 0.0;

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
                  << "=============================================\n";
    }
};

void runSimulation(const SolarArray& solar,
                   const std::vector<CircuitNode>& configuredNodes,
                   double cloudFactor,
                   int faultStartHour = -1,
                   int faultDuration = 0) {
    BatteryStorage simBatt(20.0, 8.0, 6.0, 6.0, 0.92, 0.92);
    ComputeCluster simCluster("AI/Compute Rack", 4.0, 0.5);
    MicrogridController simGrid(solar, simBatt, simCluster);
    for (const auto& n : configuredNodes) {
        simGrid.addNode(n);
    }

    std::vector<HourSnapshot> log;
    log.reserve(24);
    for (int h = 0; h < 24; ++h) {
        bool isFault = (faultStartHour >= 0 && h >= faultStartHour && h < faultStartHour + faultDuration);
        log.push_back(simGrid.stepHour(h, cloudFactor, isFault, 1.0));
    }
    simGrid.printChart(log);
    simGrid.printSummary(log, 1.0);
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
            runSimulation(solar, configuredNodes, 1.0);
        } else if (choice == 2) {
            runSimulation(solar, configuredNodes, 0.45);
        } else if (choice == 3) {
            int startHr = 12;
            int dur = 3;
            std::cout << "Fault start hour (0-23, e.g. 12 for noon): ";
            std::cin >> startHr;
            std::cout << "Fault duration in hours (e.g. 3): ";
            std::cin >> dur;
            runSimulation(solar, configuredNodes, 1.0, startHr, dur);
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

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

public:
    CircuitNode(std::string name, double drawKw, int priority)
        : name_(std::move(name)), drawKw_(drawKw), priority_(priority), online_(true) {}

    const std::string& name() const { return name_; }
    double drawKw() const { return online_ ? drawKw_ : 0.0; }
    double ratedKw() const { return drawKw_; }
    int priority() const { return priority_; }
    bool isOnline() const { return online_; }

    void setOnline(bool state) { online_ = state; }
};

class BatteryStorage {
private:
    double capacityKwh_;
    double socKwh_;
    double maxChargeKw_;
    double maxDischargeKw_;

public:
    BatteryStorage(double capacityKwh, double initialSocKwh, double maxChargeKw, double maxDischargeKw)
        : capacityKwh_(capacityKwh),
          socKwh_(std::clamp(initialSocKwh, 0.0, capacityKwh)),
          maxChargeKw_(maxChargeKw),
          maxDischargeKw_(maxDischargeKw) {}

    double socKwh() const { return socKwh_; }
    double capacityKwh() const { return capacityKwh_; }
    double socPercent() const {
        return capacityKwh_ > 0.0 ? (socKwh_ / capacityKwh_) * 100.0 : 0.0;
    }

    // Positive return = kW discharged into microgrid; negative return = kW absorbed from surplus
    double stepPowerKw(double netSurplusKw, double dtHours) {
        if (netSurplusKw >= 0.0) {
            double availableHeadroomKwh = std::max(0.0, capacityKwh_ - socKwh_);
            double maxChargeFromEnergy = availableHeadroomKwh / dtHours;
            double chargeKw = std::min({netSurplusKw, maxChargeKw_, maxChargeFromEnergy});
            socKwh_ = std::min(capacityKwh_, socKwh_ + chargeKw * dtHours);
            return -chargeKw;
        } else {
            double deficitKw = -netSurplusKw;
            double availableEnergyKw = socKwh_ / dtHours;
            double dischargeKw = std::min({deficitKw, maxDischargeKw_, availableEnergyKw});
            socKwh_ = std::max(0.0, socKwh_ - dischargeKw * dtHours);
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
    double outputKw(int hour, double cloudFactor = 1.0) const {
        if (hour < 6 || hour > 18) return 0.0;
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
    double requestedLoadKw;
    double servedLoadKw;
    int shedCount;
};

class MicrogridController {
private:
    SolarArray solar_;
    BatteryStorage battery_;
    std::vector<CircuitNode> nodes_;

public:
    MicrogridController(SolarArray solar, BatteryStorage battery)
        : solar_(solar), battery_(battery) {}

    void addNode(const CircuitNode& node) { nodes_.push_back(node); }

    double totalRatedLoadKw() const {
        double sum = 0.0;
        for (const auto& node : nodes_) sum += node.ratedKw();
        return sum;
    }

    double totalServedLoadKw() const {
        double sum = 0.0;
        for (const auto& node : nodes_) sum += node.drawKw();
        return sum;
    }

    HourSnapshot stepHour(int hour, double cloudFactor = 1.0, double dtHours = 1.0) {
        for (auto& node : nodes_) node.setOnline(true);

        double solarKw = solar_.outputKw(hour, cloudFactor);
        double requestedKw = totalRatedLoadKw();

        // Try battery discharge first to support loads above solar output
        double netBeforeBattery = solarKw - requestedKw;
        double batteryKw = battery_.stepPowerKw(netBeforeBattery, dtHours);
        double availableKw = solarKw + std::max(0.0, batteryKw);

        int shedCount = 0;
        for (int p = 3; p >= 2 && totalServedLoadKw() > availableKw + 1e-6; --p) {
            for (auto& node : nodes_) {
                if (node.priority() == p && node.isOnline()) {
                    node.setOnline(false);
                    ++shedCount;
                    if (totalServedLoadKw() <= availableKw + 1e-6) break;
                }
            }
        }

        // Recalculate battery power using actual served load so surplus can charge BESS
        double actualServedKw = totalServedLoadKw();
        double actualNet = solarKw - actualServedKw;
        batteryKw = battery_.stepPowerKw(actualNet, dtHours);

        return HourSnapshot{
            hour,
            solarKw,
            batteryKw,
            battery_.socPercent(),
            requestedKw,
            actualServedKw,
            shedCount};
    }

    void printChart(const std::vector<HourSnapshot>& log) const {
        std::cout << "\n=== 24-HOUR MICROGRID TELEMETRY CHART (1 char = 0.5 kW load/solar) ===\n";
        std::cout << "Hr | Solar | Batt kW | SoC% | Shed | Load Bar (#=Served, .=Shed)\n";
        std::cout << "---+-------+---------+------+------+-------------------------------------\n";
        for (const auto& s : log) {
            int servedBlocks = static_cast<int>(std::round(s.servedLoadKw / 0.5));
            int shedBlocks = static_cast<int>(std::round((s.requestedLoadKw - s.servedLoadKw) / 0.5));
            std::string bar(servedBlocks, '#');
            bar.append(shedBlocks, '.');

            std::cout << std::setw(2) << std::setfill('0') << s.hour << std::setfill(' ')
                      << " | " << std::setw(5) << std::fixed << std::setprecision(1) << s.solarKw
                      << " | " << std::setw(7) << std::showpos << std::setprecision(1) << s.batteryKw << std::noshowpos
                      << " | " << std::setw(3) << static_cast<int>(std::round(s.batterySocPct)) << "%"
                      << " | " << std::setw(4) << s.shedCount
                      << " | " << bar << "\n";
        }
        std::cout << "=======================================================================\n";
    }
};

int main() {
    SolarArray solar(14.0);
    BatteryStorage battery(20.0, 8.0, 6.0, 6.0);
    MicrogridController grid(solar, battery);

    grid.addNode(CircuitNode("Critical Comms/Lab", 3.5, 1));
    grid.addNode(CircuitNode("Cold Storage", 2.5, 1));
    grid.addNode(CircuitNode("HVAC Zone A", 4.0, 2));
    grid.addNode(CircuitNode("EV Charger Bay", 4.5, 3));

    int choice = -1;
    while (choice != 0) {
        std::cout << "\n1) Run 24-Hour Sunny Day Simulation\n"
                  << "2) Run 24-Hour Cloudy / Stormy Day (0.45x solar)\n"
                  << "3) Add Custom Circuit Load\n"
                  << "0) Exit\nChoice: ";
        if (!(std::cin >> choice)) break;

        if (choice == 1 || choice == 2) {
            double cloud = (choice == 1) ? 1.0 : 0.45;
            BatteryStorage simBatt(20.0, 8.0, 6.0, 6.0);
            MicrogridController simGrid(solar, simBatt);
            for (const auto& n : std::vector<CircuitNode>{
                     CircuitNode("Critical Comms/Lab", 3.5, 1),
                     CircuitNode("Cold Storage", 2.5, 1),
                     CircuitNode("HVAC Zone A", 4.0, 2),
                     CircuitNode("EV Charger Bay", 4.5, 3)}) {
                simGrid.addNode(n);
            }
            std::vector<HourSnapshot> log;
            log.reserve(24);
            for (int h = 0; h < 24; ++h) {
                log.push_back(simGrid.stepHour(h, cloud, 1.0));
            }
            simGrid.printChart(log);
        } else if (choice == 3) {
            std::string name;
            double kw = 0.0;
            int prio = 3;
            std::cout << "Circuit name (single word): ";
            std::cin >> name;
            std::cout << "Power draw (kW): ";
            std::cin >> kw;
            std::cout << "Priority (1=Critical, 2=Standard, 3=Deferrable): ";
            std::cin >> prio;
            grid.addNode(CircuitNode(name, kw, prio));
            std::cout << "Added " << name << " (" << kw << " kW, P" << prio << ").\n";
        }
    }
    return 0;
}

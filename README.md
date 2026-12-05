# Microgrid Load Balancer & Telemetry Simulator

**Priority-based microgrid dispatch and anti-chatter load-shedding simulator written in C++20.**

## Inspiration
Power outages, cloud transients, and peak demand spikes force microgrids to decide in real time which loads stay powered and which loads must be shed. Rapidly toggling circuits on and off ("chattering") damages equipment and destabilizes distribution buses. I wanted to model an object-oriented power controller that protects critical infrastructure while coordinating solar generation, battery storage, and hysteresis hold timers.

## What It Does
- **24-Hour Solar & Battery Dispatch:** Models a 14.0 kW peak bell-shaped solar array alongside a 20.0 kWh Battery Energy Storage System (BESS) with state-of-charge (SoC) tracking and charge/discharge rate limits.
- **Priority Load Shedding (`P1` / `P2` / `P3`):** Automatically preserves `P1` critical circuits (Critical Comms/Lab, Cold Storage) while shedding `P3` deferrable loads (EV Charger Bay) and `P2` standard loads (HVAC Zone A) whenever demand exceeds solar plus battery capacity.
- **Anti-Chatter Hysteresis:** Enforces configurable minimum shed hold durations on disconnected circuits so loads do not rapidly cycle on and off at generation boundaries.
- **ASCII Telemetry & Energy Accounting:** Prints an hour-by-hour terminal bar chart (`#` served vs. `.` shed) and a 24-hour energy summary breaking down solar generation, energy served per priority tier, energy shed, and final battery SoC.
- **Interactive Scenarios:** Lets operators compare a clear sunny day against a cloudy/stormy day (`0.45x` solar irradiance) or inject custom circuit loads on the fly.

## How We Built It
- **Language & Compiler:** C++20 compiled with `g++ -std=c++20 -Wall -Wextra` on Ubuntu Linux.
- **Object-Oriented Architecture (`prototype/main.cpp`):**
  - `CircuitNode`: Encapsulates rated kW draw, priority tier, online state, and hold-timer countdown logic.
  - `BatteryStorage`: Tracks stored kWh, SoC percentage, and charge/discharge power limits per timestep.
  - `SolarArray`: Computes daylight generation curves with adjustable cloud-attenuation factors.
  - `MicrogridController`: Orchestrates hourly dispatch, priority shedding, hysteresis restoration, ASCII visualization, and kWh energy totals.

## Quick Start (Build & Run)

    g++ -std=c++20 -Wall -Wextra prototype/main.cpp -o prototype/grid_sim
    ./prototype/grid_sim

## Challenges We Ran Into
Balancing battery discharge against load shedding required two-pass dispatch accounting: evaluating available battery discharge before shedding non-critical circuits, then recalculating net power after shedding so any remaining surplus charges the battery accurately. Tuning hold timers also highlighted the trade-off between minimizing unserved energy and preventing relay chatter.

## Accomplishments That I'm Proud Of
- Built a complete, dependency-free C++20 power-systems simulator from scratch during the hackathon sprint.
- Implemented realistic engineering constraints—priority tiers, BESS SoC bounds, and minimum shed hold hysteresis—in clean, readable C++ classes.
- Created an instant terminal telemetry chart that makes sunny vs. stormy grid behavior obvious during a live demo.

## What I Learned
- Structuring hardware/energy simulations with clear class boundaries (`CircuitNode`, `BatteryStorage`, `SolarArray`, `MicrogridController`) makes adding new control rules fast and bug-free.
- Quantifying performance in kWh served by priority tier and final battery SoC communicates system trade-offs much more clearly than raw instantaneous kW alone.

## What's Next
- Add a configurable battery reserve floor (e.g., reserving 20% SoC strictly for `P1` critical loads).
- Stream real-time telemetry over serial/UART from an ESP32 hardware testbed.
- Pair the telemetry log with an AI operator assistant (Gemma) to generate plain-language fault triage summaries.

## Team Members
| Name | Role | GitHub |
| :--- | :--- | :--- |
| DrVinnyBoombatz | Solo Developer (C++ Simulation & Power Systems Design) | [@DrVinnyBoombatz](https://github.com/DrVinnyBoombatz) |

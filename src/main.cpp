#include <SD.h>
#include <SPI.h>
#include <M5Cardputer.h>
#include <Preferences.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

namespace {

struct MenuPage {
    const char* title;
    const char* lines[4];
    bool diagnostic;
};

struct InaRegister {
    uint8_t address;
    const char* name;
    uint8_t size;
};

constexpr InaRegister kInaRegisters[] = {
    {0x00, "CONFIG", 2},      {0x01, "ADC_CONFIG", 2},
    {0x02, "SHUNT_CAL", 2},   {0x03, "SHUNT_TEMPCO", 2},
    {0x04, "VSHUNT", 3},      {0x05, "VBUS", 3},
    {0x06, "DIETEMP", 2},     {0x07, "CURRENT", 3},
    {0x08, "POWER", 3},       {0x09, "ENERGY", 5},
    {0x0A, "CHARGE", 5},      {0x0B, "DIAG_ALRT", 2},
    {0x0C, "SOVL", 2},        {0x0D, "SUVL", 2},
    {0x0E, "BOVL", 2},        {0x0F, "BUVL", 2},
    {0x10, "TEMP_LIMIT", 2},  {0x11, "PWR_LIMIT", 2},
    {0x3E, "MANUFACTURER", 2},{0x3F, "DEVICE_ID", 2},
};

constexpr MenuPage kPages[] = {
    {"LIVE", {"Voltage, current, power", "Energy, charge, shunt voltage",
              "INA228 die temperature", "Live sensor dashboard."}, false},
    {"I2C TEST", {"Find INA228 on Grove I2C", "Show live readings and raw registers",
                  "Read-only diagnostic screen", "Up/down pages, R scan, D alerts."}, true},
    {"BATTERY", {"Charge/discharge Ah and Wh", "SOC, runtime, voltage limits",
                 "Profile and capacity test", "External load is not controlled."}, false},
    {"GRAPH", {"Voltage, current, power, energy", "Charge, shunt voltage, chip temp",
               "Timebase, Y range, sample rate", "Up/down signal, Enter setup."}, false},
    {"THERMAL", {"INA228 die temperature", "Thermistors: future extension",
                 "External sensor input required", "Additional sensors not connected."}, false},
    {"MIN/MAX", {"Voltage, current, power extrema", "Energy, charge, shunt, temperature",
                 "Tracks while this page is open", "Save a named CSV session to SD."}, false},
    {"ANALYZER", {"Average and idle consumption", "Startup current and voltage dip",
                  "Energy, runtime and duty ratio", "Enter starts/stops a session."}, false},
    {"CALIBRATION", {"Set shunt, voltage and current scale", "Correct current zero offset",
                     "Auto-zero with load disconnected", "Values saved in NVS."}, false},
    {"SETTINGS", {"Refresh rate, temperature units", "LCD brightness and alert sound",
                  "Voltage, current and power limits", "Settings saved in NVS."}, false},
};

constexpr size_t kPageCount = sizeof(kPages) / sizeof(kPages[0]);
constexpr size_t kCarouselVisiblePages = 5;
constexpr size_t kBatteryPageIndex = 2;
constexpr size_t kGraphPageIndex = 3;
constexpr size_t kMinMaxPageIndex = 5;
constexpr size_t kAnalyzerPageIndex = 6;
constexpr size_t kCalibrationPageIndex = 7;
constexpr size_t kSettingsPageIndex = 8;
constexpr size_t kGraphSampleCapacity = 6000;
constexpr uint32_t kGraphMinDisplayRefreshMs = 100;
constexpr uint32_t kGraphRefreshIntervalsMs[] = {1000, 500, 200, 100, 50, 20, 10};
constexpr uint32_t kGraphTimeSpansSeconds[] = {5, 10, 20, 60};
constexpr size_t kGraphRangeCount = 6;
constexpr uint8_t kGraphStorageVersion = 1;
constexpr uint32_t kBatterySampleIntervalMs = 200;
constexpr uint32_t kMinMaxSampleIntervalMs = 200;
constexpr uint32_t kAnalyzerSampleIntervalMs = 200;
constexpr uint32_t kAnalyzerStableDurationMs = 1000;
constexpr uint32_t kAnalyzerStartupTimeoutMs = 15000;
constexpr double kAnalyzerIdleThresholdsA[] = {
    0.01, 0.02, 0.05, 0.1, 0.2, 0.5, 1.0};
constexpr uint16_t kRefreshIntervalsMs[] = {250, 500, 1000, 2000};
constexpr size_t kRefreshIntervalCount =
    sizeof(kRefreshIntervalsMs) / sizeof(kRefreshIntervalsMs[0]);
constexpr uint8_t kCalibrationStorageVersion = 1;
constexpr uint8_t kSettingsStorageVersion = 1;
constexpr uint32_t kBatterySaveIntervalMs = 60000;
constexpr size_t kBatteryHistoryCapacity = 8;
constexpr size_t kBatteryCurrentHistoryCapacity = 150;
constexpr uint8_t kLandscapeRotation = 0;
constexpr int kGroveSdaGpio = 1;
constexpr int kGroveSclGpio = 2;
constexpr int kSdSpiSckGpio = 40;
constexpr int kSdSpiMisoGpio = 39;
constexpr int kSdSpiMosiGpio = 14;
constexpr int kSdSpiCsGpio = 12;
constexpr uint32_t kI2cFrequency = 100000;
constexpr uint8_t kInaAddressMin = 0x40;
constexpr uint8_t kInaAddressMax = 0x4F;
constexpr uint16_t kTiManufacturerId = 0x5449;
constexpr uint16_t kIna228DeviceId = 0x0228;
constexpr double kInaCalibrationFactor = 13107.2e6;
constexpr size_t kRegisterCount = sizeof(kInaRegisters) / sizeof(kInaRegisters[0]);
constexpr size_t kRegistersPerPage = 6;
constexpr size_t kRawRegisterPageCount =
    (kRegisterCount + kRegistersPerPage - 1) / kRegistersPerPage;
constexpr size_t kSummaryPageCount = 2;
constexpr size_t kDiagnosticPageCount = kSummaryPageCount + kRawRegisterPageCount;

enum class GraphMetric : uint8_t {
    Voltage,
    Current,
    Power,
    Energy,
    Charge,
    ShuntVoltage,
    ChipTemperature,
};

enum class BatteryChemistry : uint8_t {
    Custom,
    LiIon,
    LiFePO4,
    LeadAcid,
    NiMH,
};

struct GraphMetricInfo {
    const char* name;
    const char* unit;
    bool bipolar;
    double ranges[kGraphRangeCount - 1];
};

constexpr GraphMetricInfo kGraphMetrics[] = {
    {"VOLTAGE", "V", false, {5, 10, 25, 50, 85}},
    {"CURRENT", "A", true, {0.1, 0.5, 1, 5, 20}},
    {"POWER", "W", true, {1, 5, 10, 50, 100}},
    {"ENERGY", "Wh", false, {0.1, 1, 10, 100, 1000}},
    {"CHARGE", "Ah", true, {0.01, 0.1, 1, 10, 100}},
    {"SHUNT V", "uV", true, {100, 500, 1000, 5000, 10000}},
    {"CHIP TEMP", "C", false, {25, 50, 100, 150, 200}},
};
constexpr size_t kGraphMetricCount =
    sizeof(kGraphMetrics) / sizeof(kGraphMetrics[0]);

struct GraphSample {
    uint32_t timestamp;
    float value;
};

struct GraphSettings {
    uint8_t timebaseIndex;
    uint8_t rangeIndex;
    uint8_t refreshIndex;
};

struct BatteryProfile {
    BatteryChemistry chemistry;
    uint8_t cellsInSeries;
    float capacityAh;
    float fullCellVoltage;
    float cutoffCellVoltage;
    float initialSocPct;
    bool positiveCurrentIsCharge;
};

struct BatterySession {
    float chargeInAh;
    float chargeOutAh;
    float energyInWh;
    float energyOutWh;
    float minVoltage;
    float maxVoltage;
    float startSocPct;
    uint32_t profileId;
};

struct BatteryCycleRecord {
    uint32_t sequence;
    uint32_t profileId;
    float ratedCapacityAh;
    float cutoffVoltage;
    float capacityAh;
    float energyWh;
    uint32_t durationSeconds;
    uint8_t cutoffReached;
    uint8_t chemistry;
    uint8_t cellsInSeries;
    uint8_t startedAtFull;
};

struct BatteryCurrentSample {
    uint32_t timestamp;
    float current;
};

struct CalibrationProfile {
    float shuntResistanceMilliOhm;
    float voltageGain;
    float currentGain;
    float currentOffsetA;
};

struct DeviceSettings {
    uint16_t refreshIntervalMs;
    uint8_t brightnessPercent;
    bool fahrenheit;
    bool soundEnabled;
    float lowVoltageLimitV;
    float highVoltageLimitV;
    float highCurrentLimitA;
    float highPowerLimitW;
};

enum class DiagnosticStatus {
    NotScanned,
    BusUnavailable,
    NoDevice,
    UnsupportedDevice,
    Ready,
    ReadError,
};

enum class UiScreen {
    Dashboard,
    Feature,
    Graph,
    Battery,
    BatterySetup,
    BatteryHistory,
    Diagnostic,
    MinMax,
    MinMaxFilename,
    Analyzer,
    Calibration,
    Settings,
};

UiScreen currentScreen = UiScreen::Dashboard;
size_t selectedPage = 0;
size_t diagnosticPage = 0;
bool groveI2cStarted = false;
bool moduleFound = false;
uint8_t moduleAddress = 0;
uint16_t moduleManufacturerId = 0;
uint16_t moduleDeviceId = 0;
uint64_t registerValues[kRegisterCount] = {};
bool registerValid[kRegisterCount] = {};
DiagnosticStatus diagnosticStatus = DiagnosticStatus::NotScanned;
uint32_t lastDiagnosticRefresh = 0;
GraphSample graphSamples[kGraphSampleCapacity] = {};
size_t graphSampleCount = 0;
size_t graphSampleNext = 0;
size_t graphSelectedSetting = 0;
GraphMetric graphMetric = GraphMetric::Voltage;
size_t graphTimebaseIndex = 1;
size_t graphRangeIndex = 0;
size_t graphRefreshIndex = 3;
GraphSettings graphSettingsByMetric[kGraphMetricCount] = {
    {1, 0, 3}, {1, 0, 3}, {1, 0, 3}, {1, 0, 3},
    {1, 0, 3}, {1, 0, 3}, {1, 0, 3}};
uint32_t graphStartedAt = 0;
uint32_t graphLastSampleAt = 0;
uint32_t graphLastDrawAt = 0;
double graphLatestValue = 0;
bool graphLatestValid = false;
bool graphSettingsOpen = false;
bool graphReadError = false;
bool graphUncalibrated = false;
bool graphStorageError = false;
Preferences batteryPreferences;
Preferences graphPreferences;
Preferences calibrationPreferences;
Preferences settingsPreferences;
CalibrationProfile calibrationProfile = {2.0f, 1.0f, 1.0f, 0.0f};
DeviceSettings deviceSettings = {1000, 100, false, true, 0, 0, 0, 0};
size_t calibrationSelection = 0;
size_t calibrationEditLength = 0;
char calibrationEditBuffer[16] = {};
char calibrationMessage[28] = {};
bool calibrationEditing = false;
bool calibrationStorageError = false;
size_t settingsSelection = 0;
size_t settingsEditLength = 0;
char settingsEditBuffer[16] = {};
char settingsMessage[28] = {};
bool settingsEditing = false;
bool settingsStorageError = false;
uint8_t activeAlertFlags = 0;
uint8_t previousAlertFlags = 0;
bool alertStateInitialized = false;
BatteryProfile batteryProfile = {
    BatteryChemistry::Custom, 0, 0, 0, 0, 100, true};
BatteryProfile batteryProfileDraft = {};
BatterySession batterySession = {0, 0, 0, 0, 1.0e9f, -1.0e9f, 100, 0};
BatteryCycleRecord batteryHistory[kBatteryHistoryCapacity] = {};
BatteryCurrentSample batteryCurrentHistory[kBatteryCurrentHistoryCapacity] = {};
size_t batteryHistoryCount = 0;
size_t batteryHistoryNext = 0;
size_t batteryCurrentHistoryCount = 0;
size_t batteryCurrentHistoryNext = 0;
size_t batteryProfileSelection = 0;
size_t batteryEditLength = 0;
char batteryEditBuffer[16] = {};
uint32_t batteryTotalTests = 0;
uint32_t batteryLastSampleAt = 0;
uint32_t batteryLastSaveAt = 0;
uint32_t batteryTestStartedAt = 0;
double batteryLatestVoltage = 0;
double batteryLatestCurrent = 0;
double batteryAverageCurrent = 0;
double batteryPreviousVoltage = 0;
double batteryPreviousCurrent = 0;
float batteryTestCapacityAh = 0;
float batteryTestEnergyWh = 0;
bool batteryProfileConfigured = false;
bool batteryStorageError = false;
bool batteryReadError = false;
bool batteryHasPreviousSample = false;
bool batteryTestActive = false;
bool batteryTestStoppedAtCutoff = false;
bool batteryTestStartedAtFull = false;
bool batteryProfileEditing = false;
const char* batteryProfileMessage = "";
const char* batteryTestMessage = "";
uint8_t batteryCutoffSamples = 0;
double minMaxMinimum[kGraphMetricCount] = {};
double minMaxMaximum[kGraphMetricCount] = {};
bool minMaxValid[kGraphMetricCount] = {};
size_t minMaxSampleCount = 0;
uint32_t minMaxSessionStartedAt = 0;
uint32_t minMaxLastSampleAt = 0;
bool sdBusStarted = false;
bool sdCardReady = false;
size_t minMaxFilenameLength = 0;
char minMaxFilename[25] = {};
char minMaxMessage[32] = {};
bool analyzerRunning = false;
bool analyzerHasPreviousSample = false;
bool analyzerHasData = false;
bool analyzerStartupActive = false;
bool analyzerHasStartup = false;
bool analyzerStartupStable = false;
bool analyzerStartupTimedOut = false;
bool analyzerStartupVoltageValid = false;
bool analyzerLatestValid = false;
size_t analyzerPage = 0;
size_t analyzerIdleThresholdIndex = 2;
size_t analyzerSampleCount = 0;
uint32_t analyzerSessionStartedAt = 0;
uint32_t analyzerSessionElapsedMs = 0;
uint32_t analyzerLastSampleAt = 0;
uint32_t analyzerPreviousSampleAt = 0;
uint32_t analyzerStartupStartedAt = 0;
uint32_t analyzerStartupStableSince = 0;
uint32_t analyzerStartupSettlingMs = 0;
uint32_t analyzerStartupCount = 0;
double analyzerLatestVoltage = 0;
double analyzerLatestCurrent = 0;
double analyzerLatestPower = 0;
double analyzerPreviousVoltage = 0;
double analyzerPreviousCurrent = 0;
double analyzerPreviousPower = 0;
double analyzerMinimumPower = 0;
double analyzerMaximumPower = 0;
double analyzerPeakCurrent = 0;
double analyzerPowerIntegralWs = 0;
double analyzerIntegratedSeconds = 0;
double analyzerEnergyWh = 0;
double analyzerRunningSeconds = 0;
double analyzerStandbyIntegralWs = 0;
double analyzerStandbySeconds = 0;
double analyzerStartupVoltageBefore = 0;
double analyzerStartupMinimumVoltage = 0;
double analyzerStartupPeakCurrent = 0;
double analyzerStartupPeakPower = 0;
double analyzerIdleThresholdA =
    kAnalyzerIdleThresholdsA[2];

const char* statusText();
void updateAlertState();
void returnToDashboard();

bool findRegister(uint8_t address, uint64_t& value) {
    for (size_t i = 0; i < kRegisterCount; ++i) {
        if (kInaRegisters[i].address == address) {
            if (!registerValid[i]) {
                return false;
            }
            value = registerValues[i];
            return true;
        }
    }
    return false;
}

double shuntResistanceOhms() {
    return calibrationProfile.shuntResistanceMilliOhm * 0.001;
}

double calibrateVoltage(double voltage) {
    return voltage * calibrationProfile.voltageGain;
}

double calibrateCurrent(double current) {
    return current * calibrationProfile.currentGain +
           calibrationProfile.currentOffsetA;
}

double displayTemperature(double celsius) {
    return deviceSettings.fahrenheit ? celsius * 9.0 / 5.0 + 32.0 : celsius;
}

const char* temperatureUnit() {
    return deviceSettings.fahrenheit ? "F" : "C";
}

const char* graphMetricUnit(size_t index) {
    return index == static_cast<size_t>(GraphMetric::ChipTemperature)
               ? temperatureUnit()
               : kGraphMetrics[index].unit;
}

bool readRegister(uint8_t address, uint8_t reg, uint8_t size, uint64_t& value) {
    uint8_t bytes[5] = {};
    if (!M5Cardputer.Ex_I2C.readRegister(address, reg, bytes, size, kI2cFrequency)) {
        return false;
    }

    value = 0;
    for (uint8_t i = 0; i < size; ++i) {
        value = (value << 8) | bytes[i];
    }
    return true;
}

int64_t signExtend(uint64_t value, uint8_t bitCount) {
    const uint64_t mask = (uint64_t(1) << bitCount) - 1;
    const uint64_t signBit = uint64_t(1) << (bitCount - 1);
    value &= mask;
    return (value & signBit) ? static_cast<int64_t>(value | ~mask)
                             : static_cast<int64_t>(value);
}

void readAllRegisters() {
    bool allReadsSucceeded = true;
    for (size_t i = 0; i < kRegisterCount; ++i) {
        if (kInaRegisters[i].address == 0x0B) {
            registerValid[i] = false;
            continue;
        }
        registerValid[i] = readRegister(moduleAddress, kInaRegisters[i].address,
                                        kInaRegisters[i].size, registerValues[i]);
        allReadsSucceeded = allReadsSucceeded && registerValid[i];
    }
    diagnosticStatus = allReadsSucceeded ? DiagnosticStatus::Ready
                                         : DiagnosticStatus::ReadError;
    lastDiagnosticRefresh = millis();
    updateAlertState();
}

bool readInaMetricSnapshot(double values[], bool valid[]) {
    for (size_t i = 0; i < kGraphMetricCount; ++i) {
        values[i] = 0;
        valid[i] = false;
    }
    if (!moduleFound) {
        return false;
    }

    readAllRegisters();
    uint64_t config = 0;
    uint64_t shuntCal = 0;
    uint64_t raw = 0;
    const bool configValid = findRegister(0x00, config);
    const bool shuntCalValid = findRegister(0x02, shuntCal);
    const double currentLsb =
        configValid && shuntCalValid && shuntCal > 0
            ? static_cast<double>(shuntCal) /
                  (kInaCalibrationFactor * shuntResistanceOhms() *
                   (((config >> 4) & 1) ? 4.0 : 1.0))
            : 0;
    bool anyValid = false;
    double busVoltage = 0;
    double shuntVoltageUv = 0;
    double current = 0;
    bool busValid = false;
    bool shuntValid = false;
    bool currentValid = false;
    const size_t voltageIndex = static_cast<size_t>(GraphMetric::Voltage);
    const size_t currentIndex = static_cast<size_t>(GraphMetric::Current);
    const size_t powerIndex = static_cast<size_t>(GraphMetric::Power);
    const size_t energyIndex = static_cast<size_t>(GraphMetric::Energy);
    const size_t chargeIndex = static_cast<size_t>(GraphMetric::Charge);
    const size_t shuntIndex = static_cast<size_t>(GraphMetric::ShuntVoltage);
    const size_t temperatureIndex =
        static_cast<size_t>(GraphMetric::ChipTemperature);

    if (findRegister(0x05, raw)) {
        busVoltage = calibrateVoltage(static_cast<double>(raw >> 4) *
                                      195.3125e-6);
        values[voltageIndex] = busVoltage;
        valid[voltageIndex] = true;
        busValid = true;
        anyValid = true;
    }
    if (findRegister(0x04, raw)) {
        const double shuntLsbUv = ((config >> 4) & 1) ? 0.078125 : 0.3125;
        shuntVoltageUv =
            static_cast<double>(signExtend(raw >> 4, 20)) * shuntLsbUv;
        values[shuntIndex] = shuntVoltageUv;
        valid[shuntIndex] = true;
        shuntValid = true;
        anyValid = true;
    }
    if (currentLsb > 0 && findRegister(0x07, raw)) {
        current = calibrateCurrent(
            static_cast<double>(signExtend(raw >> 4, 20)) * currentLsb);
        currentValid = true;
    } else if (shuntValid) {
        current = calibrateCurrent(shuntVoltageUv * 1.0e-6 /
                                   shuntResistanceOhms());
        currentValid = true;
    }
    if (currentValid) {
        values[currentIndex] = current;
        valid[currentIndex] = true;
        anyValid = true;
    }

    if (currentLsb > 0 && findRegister(0x08, raw)) {
        values[powerIndex] = static_cast<double>(raw) * 3.2 * currentLsb *
                             calibrationProfile.currentGain *
                             calibrationProfile.voltageGain;
        valid[powerIndex] = true;
        anyValid = true;
    } else if (busValid && currentValid) {
        values[powerIndex] = busVoltage * current;
        valid[powerIndex] = true;
        anyValid = true;
    }
    if (currentLsb > 0 && findRegister(0x09, raw)) {
        values[energyIndex] = static_cast<double>(raw) * 16.0 * 3.2 *
                              currentLsb * calibrationProfile.currentGain *
                              calibrationProfile.voltageGain / 3600.0;
        valid[energyIndex] = true;
        anyValid = true;
    }
    if (currentLsb > 0 && findRegister(0x0A, raw)) {
        values[chargeIndex] =
            static_cast<double>(signExtend(raw, 40)) * currentLsb *
            calibrationProfile.currentGain / 3600.0;
        valid[chargeIndex] = true;
        anyValid = true;
    }
    if (findRegister(0x06, raw)) {
        values[temperatureIndex] = displayTemperature(
            static_cast<double>(signExtend(raw, 16)) * 0.0078125);
        valid[temperatureIndex] = true;
        anyValid = true;
    }
    return anyValid;
}

void updateAlertState() {
    uint8_t flags = 0;
    uint64_t raw = 0;
    uint64_t config = 0;
    uint64_t shuntCal = 0;
    if (!moduleFound || !findRegister(0x05, raw)) {
        activeAlertFlags = 0;
        return;
    }

    const double voltage =
        calibrateVoltage(static_cast<double>(raw >> 4) * 195.3125e-6);
    if (deviceSettings.lowVoltageLimitV > 0 &&
        voltage < deviceSettings.lowVoltageLimitV) {
        flags |= 1U << 0;
    }
    if (deviceSettings.highVoltageLimitV > 0 &&
        voltage > deviceSettings.highVoltageLimitV) {
        flags |= 1U << 1;
    }

    double current = 0;
    bool currentValid = false;
    if (findRegister(0x00, config) && findRegister(0x02, shuntCal) &&
        shuntCal > 0 && findRegister(0x07, raw)) {
        const double currentLsb =
            static_cast<double>(shuntCal) /
            (kInaCalibrationFactor * shuntResistanceOhms() *
             (((config >> 4) & 1) ? 4.0 : 1.0));
        current = calibrateCurrent(
            static_cast<double>(signExtend(raw >> 4, 20)) * currentLsb);
        currentValid = true;
    }
    if (currentValid && deviceSettings.highCurrentLimitA > 0 &&
        fabs(current) > deviceSettings.highCurrentLimitA) {
        flags |= 1U << 2;
    }
    if (currentValid && deviceSettings.highPowerLimitW > 0 &&
        fabs(voltage * current) > deviceSettings.highPowerLimitW) {
        flags |= 1U << 3;
    }

    activeAlertFlags = flags;
    if (!alertStateInitialized) {
        previousAlertFlags = flags;
        alertStateInitialized = true;
    } else if (flags != 0 && (flags & ~previousAlertFlags) != 0 &&
               deviceSettings.soundEnabled) {
        M5Cardputer.Speaker.tone(1400, 120);
        previousAlertFlags = flags;
    } else {
        previousAlertFlags = flags;
    }
}

bool persistCalibrationSettings() {
    if (!calibrationPreferences.begin("vyacalib", false)) {
        calibrationStorageError = true;
        return false;
    }
    bool saved =
        calibrationPreferences.putUChar("version", kCalibrationStorageVersion) == 1;
    saved = calibrationPreferences.putFloat(
                "shunt_mohm", calibrationProfile.shuntResistanceMilliOhm) == 4 &&
            saved;
    saved = calibrationPreferences.putFloat("voltage_gain",
                                             calibrationProfile.voltageGain) == 4 &&
            saved;
    saved = calibrationPreferences.putFloat("current_gain",
                                             calibrationProfile.currentGain) == 4 &&
            saved;
    saved = calibrationPreferences.putFloat("current_offset",
                                             calibrationProfile.currentOffsetA) == 4 &&
            saved;
    calibrationPreferences.end();
    calibrationStorageError = !saved;
    return saved;
}

void loadCalibrationSettings() {
    if (!calibrationPreferences.begin("vyacalib", false)) {
        calibrationStorageError = true;
        return;
    }
    if (calibrationPreferences.getUChar("version", 0) ==
        kCalibrationStorageVersion) {
        CalibrationProfile loaded = {
            calibrationPreferences.getFloat("shunt_mohm", 2.0f),
            calibrationPreferences.getFloat("voltage_gain", 1.0f),
            calibrationPreferences.getFloat("current_gain", 1.0f),
            calibrationPreferences.getFloat("current_offset", 0.0f)};
        if (loaded.shuntResistanceMilliOhm >= 0.1f &&
            loaded.shuntResistanceMilliOhm <= 100.0f &&
            loaded.voltageGain >= 0.5f && loaded.voltageGain <= 1.5f &&
            loaded.currentGain >= 0.5f && loaded.currentGain <= 1.5f &&
            loaded.currentOffsetA >= -1.0f &&
            loaded.currentOffsetA <= 1.0f) {
            calibrationProfile = loaded;
        } else {
            calibrationStorageError = true;
        }
    }
    calibrationPreferences.end();
}

bool persistDeviceSettings() {
    if (!settingsPreferences.begin("vyasett", false)) {
        settingsStorageError = true;
        return false;
    }
    bool saved =
        settingsPreferences.putUChar("version", kSettingsStorageVersion) == 1;
    saved = settingsPreferences.putUShort("refresh",
                                           deviceSettings.refreshIntervalMs) == 2 &&
            saved;
    saved = settingsPreferences.putUChar("brightness",
                                          deviceSettings.brightnessPercent) == 1 &&
            saved;
    saved = settingsPreferences.putBool("fahrenheit",
                                         deviceSettings.fahrenheit) == 1 &&
            saved;
    saved = settingsPreferences.putBool("sound",
                                         deviceSettings.soundEnabled) == 1 &&
            saved;
    saved = settingsPreferences.putFloat("low_voltage",
                                          deviceSettings.lowVoltageLimitV) == 4 &&
            saved;
    saved = settingsPreferences.putFloat("high_voltage",
                                          deviceSettings.highVoltageLimitV) == 4 &&
            saved;
    saved = settingsPreferences.putFloat("high_current",
                                          deviceSettings.highCurrentLimitA) == 4 &&
            saved;
    saved = settingsPreferences.putFloat("high_power",
                                          deviceSettings.highPowerLimitW) == 4 &&
            saved;
    settingsPreferences.end();
    settingsStorageError = !saved;
    return saved;
}

void loadDeviceSettings() {
    if (!settingsPreferences.begin("vyasett", false)) {
        settingsStorageError = true;
        return;
    }
    if (settingsPreferences.getUChar("version", 0) == kSettingsStorageVersion) {
        DeviceSettings loaded = {
            settingsPreferences.getUShort("refresh", 1000),
            settingsPreferences.getUChar("brightness", 100),
            settingsPreferences.getBool("fahrenheit", false),
            settingsPreferences.getBool("sound", true),
            settingsPreferences.getFloat("low_voltage", 0),
            settingsPreferences.getFloat("high_voltage", 0),
            settingsPreferences.getFloat("high_current", 0),
            settingsPreferences.getFloat("high_power", 0)};
        bool validRefresh = false;
        for (size_t i = 0; i < kRefreshIntervalCount; ++i) {
            validRefresh = validRefresh ||
                           loaded.refreshIntervalMs == kRefreshIntervalsMs[i];
        }
        if (validRefresh && loaded.brightnessPercent >= 10 &&
            loaded.brightnessPercent <= 100 &&
            loaded.lowVoltageLimitV >= 0 && loaded.lowVoltageLimitV <= 85 &&
            loaded.highVoltageLimitV >= 0 && loaded.highVoltageLimitV <= 85 &&
            loaded.highCurrentLimitA >= 0 &&
            loaded.highCurrentLimitA <= 20.48f &&
            loaded.highPowerLimitW >= 0 &&
            loaded.highPowerLimitW <= 1740.8f) {
            deviceSettings = loaded;
        } else {
            settingsStorageError = true;
        }
    }
    settingsPreferences.end();
}

void scanIna228() {
    moduleFound = false;
    activeAlertFlags = 0;
    diagnosticStatus = DiagnosticStatus::NotScanned;
    for (size_t i = 0; i < kRegisterCount; ++i) {
        registerValid[i] = false;
    }

    auto& bus = M5Cardputer.Ex_I2C;
    if (!bus.isEnabled()) {
        diagnosticStatus = DiagnosticStatus::BusUnavailable;
        return;
    }

    if (!groveI2cStarted) {
        groveI2cStarted = bus.begin();
        if (!groveI2cStarted) {
            diagnosticStatus = DiagnosticStatus::BusUnavailable;
            return;
        }
    }

    bool foundAnyI2cDevice = false;
    uint8_t firstI2cAddress = 0;
    for (uint8_t address = kInaAddressMin; address <= kInaAddressMax; ++address) {
        if (!bus.scanID(address, kI2cFrequency)) {
            continue;
        }

        if (!foundAnyI2cDevice) {
            foundAnyI2cDevice = true;
            firstI2cAddress = address;
        }

        uint64_t manufacturer = 0;
        uint64_t device = 0;
        if (!readRegister(address, 0x3E, 2, manufacturer) ||
            !readRegister(address, 0x3F, 2, device)) {
            continue;
        }

        if (manufacturer == kTiManufacturerId &&
            ((device >> 4) & 0x0FFF) == kIna228DeviceId) {
            moduleAddress = address;
            moduleManufacturerId = static_cast<uint16_t>(manufacturer);
            moduleDeviceId = static_cast<uint16_t>((device >> 4) & 0x0FFF);
            moduleFound = true;
            readAllRegisters();
            return;
        }
    }

    if (foundAnyI2cDevice) {
        moduleAddress = firstI2cAddress;
        uint64_t manufacturer = 0;
        uint64_t device = 0;
        if (readRegister(firstI2cAddress, 0x3E, 2, manufacturer)) {
            moduleManufacturerId = static_cast<uint16_t>(manufacturer);
        }
        if (readRegister(firstI2cAddress, 0x3F, 2, device)) {
            moduleDeviceId = static_cast<uint16_t>((device >> 4) & 0x0FFF);
        }
        diagnosticStatus = DiagnosticStatus::UnsupportedDevice;
    } else {
        diagnosticStatus = DiagnosticStatus::NoDevice;
    }
    lastDiagnosticRefresh = millis();
}

void drawDashboardCard(int x, int y, const char* label, const char* value,
                       uint16_t color, bool drawFrame) {
    auto& display = M5Cardputer.Display;
    constexpr int cardWidth = 112;
    constexpr int cardHeight = 28;
    if (drawFrame) {
        display.drawRect(x, y, cardWidth, cardHeight, color);
    }
    display.setTextColor(color);
    display.setCursor(x + 4, y + 3);
    display.print(label);
    display.setTextColor(WHITE);
    display.setCursor(x + 4, y + 15);
    display.print(value);
}

void drawCarouselIcon(size_t pageIndex, int centerX, int top, uint16_t color) {
    auto& display = M5Cardputer.Display;
    switch (pageIndex) {
        case 0:
            display.drawLine(centerX - 8, top + 8, centerX - 4, top + 8, color);
            display.drawLine(centerX - 4, top + 8, centerX - 1, top + 3, color);
            display.drawLine(centerX - 1, top + 3, centerX + 2, top + 12, color);
            display.drawLine(centerX + 2, top + 12, centerX + 5, top + 6, color);
            display.drawLine(centerX + 5, top + 6, centerX + 8, top + 6, color);
            break;
        case 1:
            display.drawRect(centerX - 6, top + 2, 12, 12, color);
            display.drawFastHLine(centerX - 3, top + 5, 6, color);
            display.drawFastHLine(centerX - 3, top + 8, 6, color);
            display.drawFastHLine(centerX - 3, top + 11, 6, color);
            break;
        case 2:
            display.drawRect(centerX - 7, top + 4, 13, 9, color);
            display.fillRect(centerX + 6, top + 6, 2, 5, color);
            display.fillRect(centerX - 5, top + 6, 7, 5, color);
            break;
        case 3:
            display.drawFastHLine(centerX - 7, top + 13, 15, color);
            display.drawFastVLine(centerX - 7, top + 2, 12, color);
            display.drawLine(centerX - 5, top + 10, centerX - 1, top + 7, color);
            display.drawLine(centerX - 1, top + 7, centerX + 2, top + 9, color);
            display.drawLine(centerX + 2, top + 9, centerX + 7, top + 3, color);
            break;
        case 4:
            display.drawFastHLine(centerX - 3, top + 4, 10, color);
            display.drawFastHLine(centerX - 3, top + 8, 10, color);
            display.drawFastHLine(centerX - 3, top + 12, 10, color);
            display.fillCircle(centerX - 6, top + 4, 1, color);
            display.fillCircle(centerX - 6, top + 8, 1, color);
            display.fillCircle(centerX - 6, top + 12, 1, color);
            break;
        case 5:
            display.drawRoundRect(centerX - 3, top + 2, 6, 11, 3, color);
            display.drawCircle(centerX, top + 12, 4, color);
            display.drawFastVLine(centerX, top + 5, 6, color);
            break;
        case 6:
            display.drawFastVLine(centerX - 5, top + 2, 12, color);
            display.drawFastVLine(centerX, top + 2, 12, color);
            display.drawFastVLine(centerX + 5, top + 2, 12, color);
            display.drawFastHLine(centerX - 8, top + 5, 6, color);
            display.drawFastHLine(centerX - 3, top + 10, 6, color);
            display.drawFastHLine(centerX + 2, top + 7, 6, color);
            break;
        case 7:
            display.drawCircle(centerX - 1, top + 7, 5, color);
            display.drawLine(centerX + 3, top + 11, centerX + 8, top + 15, color);
            display.drawLine(centerX - 4, top + 8, centerX - 2, top + 5, color);
            display.drawLine(centerX - 2, top + 5, centerX, top + 9, color);
            display.drawLine(centerX, top + 9, centerX + 2, top + 6, color);
            break;
        case 8:
            display.drawCircle(centerX, top + 8, 6, color);
            display.drawCircle(centerX, top + 8, 2, color);
            display.drawFastHLine(centerX - 8, top + 8, 4, color);
            display.drawFastHLine(centerX + 4, top + 8, 4, color);
            display.drawFastVLine(centerX, top, 4, color);
            display.drawFastVLine(centerX, top + 12, 4, color);
            break;
        default:
            display.drawCircle(centerX, top + 8, 5, color);
            display.drawCircle(centerX, top + 8, 2, color);
            display.drawFastHLine(centerX - 8, top + 8, 3, color);
            display.drawFastHLine(centerX + 5, top + 8, 3, color);
            display.drawFastVLine(centerX, top, 3, color);
            display.drawFastVLine(centerX, top + 13, 3, color);
            break;
    }
}

void drawNavigationCarousel() {
    auto& display = M5Cardputer.Display;
    static const char* const labels[kPageCount] = {
        "LIVE", "I2C", "BATT", "GRAPH", "TEMP",
        "MINMAX", "ANLZR", "CAL", "SET"};
    constexpr int top = 99;
    constexpr int slotWidth = 48;
    constexpr int tileHeight = 35;
    size_t firstPage = 0;
    if (kPageCount > kCarouselVisiblePages &&
        selectedPage >= kCarouselVisiblePages / 2) {
        firstPage = selectedPage - kCarouselVisiblePages / 2;
        const size_t lastFirstPage = kPageCount - kCarouselVisiblePages;
        if (firstPage > lastFirstPage) {
            firstPage = lastFirstPage;
        }
    }

    display.drawFastHLine(0, top - 1, display.width(), DARKGREY);
    for (size_t slot = 0; slot < kCarouselVisiblePages; ++slot) {
        const size_t pageIndex = firstPage + slot;
        const int x = static_cast<int>(slot) * slotWidth + 1;
        const bool selected = pageIndex == selectedPage;
        const uint16_t color = selected ? CYAN : LIGHTGREY;
        if (selected) {
            display.fillRect(x, top, slotWidth - 2, tileHeight, display.color565(0, 35, 65));
        }
        display.drawRect(x, top, slotWidth - 2, tileHeight,
                         selected ? CYAN : DARKGREY);
        drawCarouselIcon(pageIndex, x + (slotWidth - 2) / 2, top + 1, color);
        display.setTextColor(color);
        display.setCursor(x + 2, top + 23);
        display.print(labels[pageIndex]);
    }
}

void drawDashboard() {
    auto& display = M5Cardputer.Display;
    display.fillScreen(BLACK);
    display.setTextSize(1);

    uint64_t config = 0;
    uint64_t shuntCal = 0;
    uint64_t raw = 0;
    findRegister(0x00, config);
    findRegister(0x02, shuntCal);
    const double currentLsb = shuntCal == 0
                                  ? 0
                                  : static_cast<double>(shuntCal) /
                                        (kInaCalibrationFactor *
                                         shuntResistanceOhms() *
                                         (((config >> 4) & 1) ? 4.0 : 1.0));

    char voltageText[24] = "---";
    char currentText[24] = "---";
    char powerText[24] = "---";
    char energyText[24] = "UNCAL";
    char chargeText[24] = "UNCAL";
    char temperatureText[24] = "---";

    uint64_t busRaw = 0;
    double busVoltage = 0;
    const bool busValid = moduleFound && findRegister(0x05, busRaw);
    if (busValid) {
        busVoltage = calibrateVoltage(static_cast<double>(busRaw >> 4) *
                                      195.3125e-6);
        snprintf(voltageText, sizeof(voltageText), "%.3f V", busVoltage);
    }

    uint64_t shuntRaw = 0;
    double shuntUv = 0;
    const bool shuntValid = moduleFound && findRegister(0x04, shuntRaw);
    if (shuntValid) {
        const double shuntLsbUv = ((config >> 4) & 1) ? 0.078125 : 0.3125;
        shuntUv = static_cast<double>(signExtend(shuntRaw >> 4, 20)) *
                  shuntLsbUv;
    }

    double current = 0;
    bool currentValid = false;
    if (currentLsb > 0 && findRegister(0x07, raw)) {
        current = calibrateCurrent(
            static_cast<double>(signExtend(raw >> 4, 20)) * currentLsb);
        currentValid = true;
    } else if (shuntValid) {
        current = calibrateCurrent(shuntUv * 1.0e-6 /
                                   shuntResistanceOhms());
        currentValid = true;
    }
    if (currentValid) {
        snprintf(currentText, sizeof(currentText), "%+.3f A", current);
    }

    if (currentLsb > 0 && findRegister(0x08, raw)) {
        snprintf(powerText, sizeof(powerText), "%.2f W",
                 static_cast<double>(raw) * 3.2 * currentLsb *
                     calibrationProfile.currentGain *
                     calibrationProfile.voltageGain);
    } else if (busValid && currentValid) {
        snprintf(powerText, sizeof(powerText), "%.2f W", busVoltage * current);
    }

    if (currentLsb > 0 && findRegister(0x09, raw)) {
        const double energyWh =
            static_cast<double>(raw) * 16.0 * 3.2 * currentLsb *
            calibrationProfile.currentGain * calibrationProfile.voltageGain /
            3600.0;
        snprintf(energyText, sizeof(energyText), "%.3f Wh", energyWh);
    }

    if (currentLsb > 0 && findRegister(0x0A, raw)) {
        const double chargeAh =
            static_cast<double>(signExtend(raw, 40)) * currentLsb *
            calibrationProfile.currentGain / 3600.0;
        snprintf(chargeText, sizeof(chargeText), "%+.3f Ah", chargeAh);
    }

    if (moduleFound && findRegister(0x06, raw)) {
        snprintf(temperatureText, sizeof(temperatureText), "%.1f %s",
                 displayTemperature(
                     static_cast<double>(signExtend(raw, 16)) * 0.0078125),
                 temperatureUnit());
    }

    const uint16_t blue = display.color565(35, 145, 255);
    const uint16_t green = display.color565(45, 230, 115);
    const uint16_t orange = display.color565(255, 160, 45);
    const uint16_t purple = display.color565(190, 85, 255);
    const uint16_t cyan = display.color565(25, 220, 220);
    const uint16_t pink = display.color565(255, 75, 140);
    drawDashboardCard(5, 2, "VOLTAGE", voltageText,
                      activeAlertFlags & 0x03 ? RED : blue, true);
    drawDashboardCard(123, 2, "CURRENT", currentText,
                      activeAlertFlags & (1U << 2) ? RED : green, true);
    drawDashboardCard(5, 33, "POWER", powerText,
                      activeAlertFlags & (1U << 3) ? RED : orange, true);
    drawDashboardCard(123, 33, "ENERGY", energyText, purple, true);
    drawDashboardCard(5, 64, "CHARGE", chargeText, cyan, true);
    drawDashboardCard(123, 64, "CHIP TEMP", temperatureText, pink,
                      true);
    drawNavigationCarousel();
}

void resetGraphHistory() {
    graphSampleCount = 0;
    graphSampleNext = 0;
    graphStartedAt = millis();
    graphLastSampleAt = 0;
    graphLatestValid = false;
    graphReadError = false;
    graphUncalibrated = false;
}

void saveActiveGraphSettings() {
    GraphSettings& settings =
        graphSettingsByMetric[static_cast<size_t>(graphMetric)];
    settings.timebaseIndex = static_cast<uint8_t>(graphTimebaseIndex);
    settings.rangeIndex = static_cast<uint8_t>(graphRangeIndex);
    settings.refreshIndex = static_cast<uint8_t>(graphRefreshIndex);
}

void applyActiveGraphSettings() {
    const GraphSettings& settings =
        graphSettingsByMetric[static_cast<size_t>(graphMetric)];
    graphTimebaseIndex = settings.timebaseIndex;
    graphRangeIndex = settings.rangeIndex;
    graphRefreshIndex = settings.refreshIndex;
}

bool persistGraphSettings() {
    saveActiveGraphSettings();
    if (!graphPreferences.begin("vyagraph", false)) {
        graphStorageError = true;
        return false;
    }

    bool saved =
        graphPreferences.putBytes("perMetric", graphSettingsByMetric,
                                  sizeof(graphSettingsByMetric)) ==
        sizeof(graphSettingsByMetric);
    saved = graphPreferences.putUChar(
                "signal", static_cast<uint8_t>(graphMetric)) == 1 &&
            saved;
    saved = graphPreferences.putUChar("version", kGraphStorageVersion) == 1 &&
            saved;
    graphPreferences.end();
    graphStorageError = !saved;
    return saved;
}

void loadGraphSettings() {
    if (!graphPreferences.begin("vyagraph", false)) {
        graphStorageError = true;
        return;
    }

    const uint8_t version = graphPreferences.getUChar("version", 0);
    if (version == kGraphStorageVersion) {
        if (graphPreferences.getBytesLength("perMetric") ==
            sizeof(graphSettingsByMetric)) {
            if (graphPreferences.getBytes("perMetric", graphSettingsByMetric,
                                          sizeof(graphSettingsByMetric)) ==
                sizeof(graphSettingsByMetric)) {
                const size_t timebaseCount =
                    sizeof(kGraphTimeSpansSeconds) /
                    sizeof(kGraphTimeSpansSeconds[0]);
                const size_t refreshCount =
                    sizeof(kGraphRefreshIntervalsMs) /
                    sizeof(kGraphRefreshIntervalsMs[0]);
                for (size_t i = 0; i < kGraphMetricCount; ++i) {
                    const GraphSettings& settings = graphSettingsByMetric[i];
                    if (settings.timebaseIndex >= timebaseCount ||
                        settings.rangeIndex >= kGraphRangeCount ||
                        settings.refreshIndex >= refreshCount) {
                        graphSettingsByMetric[i] = {1, 0, 3};
                        graphStorageError = true;
                    }
                }
            } else {
                for (size_t i = 0; i < kGraphMetricCount; ++i) {
                    graphSettingsByMetric[i] = {1, 0, 3};
                }
                graphStorageError = true;
            }
        } else {
            graphStorageError = true;
        }

        const uint8_t savedMetric = graphPreferences.getUChar("signal", 0);
        if (savedMetric < kGraphMetricCount) {
            graphMetric = static_cast<GraphMetric>(savedMetric);
        } else {
            graphStorageError = true;
        }
    } else if (version != 0) {
        graphStorageError = true;
    }

    graphPreferences.end();
    applyActiveGraphSettings();
}

void selectGraphMetric(GraphMetric metric) {
    if (metric == graphMetric) {
        return;
    }
    saveActiveGraphSettings();
    graphMetric = metric;
    applyActiveGraphSettings();
    persistGraphSettings();
    resetGraphHistory();
}

bool readGraphCalibration(uint64_t& config, double& currentLsb) {
    uint64_t shuntCal = 0;
    if (!readRegister(moduleAddress, 0x00, 2, config) ||
        !readRegister(moduleAddress, 0x02, 2, shuntCal)) {
        return false;
    }

    currentLsb = shuntCal == 0
                     ? 0
                     : static_cast<double>(shuntCal) /
                           (kInaCalibrationFactor * shuntResistanceOhms() *
                            (((config >> 4) & 1) ? 4.0 : 1.0));
    return true;
}

bool readGraphCurrent(uint64_t config, double currentLsb, double& current) {
    uint64_t raw = 0;
    if (currentLsb > 0) {
        if (!readRegister(moduleAddress, 0x07, 3, raw)) {
            return false;
        }
        current = calibrateCurrent(
            static_cast<double>(signExtend(raw >> 4, 20)) * currentLsb);
        return true;
    }

    if (!readRegister(moduleAddress, 0x04, 3, raw)) {
        return false;
    }
    const double shuntLsbUv = ((config >> 4) & 1) ? 0.078125 : 0.3125;
    const double shuntUv =
        static_cast<double>(signExtend(raw >> 4, 20)) * shuntLsbUv;
    current = calibrateCurrent(shuntUv * 1.0e-6 / shuntResistanceOhms());
    return true;
}

bool readGraphValue(double& value, bool& uncalibrated) {
    uncalibrated = false;
    uint64_t config = 0;
    double currentLsb = 0;
    const bool needsCalibration =
        graphMetric == GraphMetric::Current || graphMetric == GraphMetric::Power ||
        graphMetric == GraphMetric::Energy || graphMetric == GraphMetric::Charge ||
        graphMetric == GraphMetric::ShuntVoltage;
    if (needsCalibration && !readGraphCalibration(config, currentLsb)) {
        return false;
    }

    uint64_t raw = 0;
    switch (graphMetric) {
        case GraphMetric::Voltage:
            if (!readRegister(moduleAddress, 0x05, 3, raw)) {
                return false;
            }
            value = calibrateVoltage(static_cast<double>(raw >> 4) *
                                     195.3125e-6);
            return true;
        case GraphMetric::Current:
            return readGraphCurrent(config, currentLsb, value);
        case GraphMetric::Power:
            if (currentLsb > 0) {
                if (!readRegister(moduleAddress, 0x08, 3, raw)) {
                    return false;
                }
                value = static_cast<double>(raw) * 3.2 * currentLsb *
                        calibrationProfile.currentGain *
                        calibrationProfile.voltageGain;
                return true;
            } else {
                uint64_t busRaw = 0;
                double current = 0;
                if (!readRegister(moduleAddress, 0x05, 3, busRaw) ||
                    !readGraphCurrent(config, currentLsb, current)) {
                    return false;
                }
                const double voltage = calibrateVoltage(
                    static_cast<double>(busRaw >> 4) * 195.3125e-6);
                value = voltage * current;
                return true;
            }
        case GraphMetric::Energy:
            if (currentLsb <= 0) {
                uncalibrated = true;
                return false;
            }
            if (!readRegister(moduleAddress, 0x09, 5, raw)) {
                return false;
            }
            value = static_cast<double>(raw) * 16.0 * 3.2 * currentLsb *
                    calibrationProfile.currentGain *
                    calibrationProfile.voltageGain / 3600.0;
            return true;
        case GraphMetric::Charge:
            if (currentLsb <= 0) {
                uncalibrated = true;
                return false;
            }
            if (!readRegister(moduleAddress, 0x0A, 5, raw)) {
                return false;
            }
            value = static_cast<double>(signExtend(raw, 40)) * currentLsb *
                    calibrationProfile.currentGain / 3600.0;
            return true;
        case GraphMetric::ShuntVoltage: {
            if (!readRegister(moduleAddress, 0x04, 3, raw)) {
                return false;
            }
            const double shuntLsbUv = ((config >> 4) & 1) ? 0.078125 : 0.3125;
            value = static_cast<double>(signExtend(raw >> 4, 20)) * shuntLsbUv;
            return true;
        }
        case GraphMetric::ChipTemperature:
            if (!readRegister(moduleAddress, 0x06, 2, raw)) {
                return false;
            }
            value = displayTemperature(
                static_cast<double>(signExtend(raw, 16)) * 0.0078125);
            return true;
    }
    return false;
}

void sampleGraph() {
    double value = 0;
    bool uncalibrated = false;
    const bool valid = moduleFound && readGraphValue(value, uncalibrated);
    graphReadError = moduleFound && !valid && !uncalibrated;
    graphUncalibrated = moduleFound && uncalibrated;
    if (valid) {
        const uint32_t now = millis();
        graphSamples[graphSampleNext] = {now, static_cast<float>(value)};
        graphSampleNext = (graphSampleNext + 1) % kGraphSampleCapacity;
        if (graphSampleCount < kGraphSampleCapacity) {
            ++graphSampleCount;
        }
        graphLatestValue = value;
        graphLatestValid = true;
    }
    graphLastSampleAt = millis();
}

void getGraphRange(uint32_t now, double& minimum, double& maximum) {
    const GraphMetricInfo& metric =
        kGraphMetrics[static_cast<size_t>(graphMetric)];
    if (graphRangeIndex > 0) {
        double range = metric.ranges[graphRangeIndex - 1];
        if (graphMetric == GraphMetric::ChipTemperature) {
            range = displayTemperature(range);
        }
        minimum = metric.bipolar
                      ? -range
                      : (graphMetric == GraphMetric::ChipTemperature &&
                                 deviceSettings.fahrenheit
                             ? 32.0
                             : 0.0);
        maximum = range;
        return;
    }

    const uint32_t spanMs = kGraphTimeSpansSeconds[graphTimebaseIndex] * 1000;
    const uint32_t elapsed = now - graphStartedAt;
    const uint32_t windowStart = elapsed > spanMs ? now - spanMs : graphStartedAt;
    const size_t oldest =
        (graphSampleNext + kGraphSampleCapacity - graphSampleCount) %
        kGraphSampleCapacity;
    bool found = false;
    for (size_t i = 0; i < graphSampleCount; ++i) {
        const GraphSample& sample =
            graphSamples[(oldest + i) % kGraphSampleCapacity];
        if (static_cast<int32_t>(sample.timestamp - windowStart) < 0 ||
            static_cast<int32_t>(now - sample.timestamp) < 0) {
            continue;
        }
        if (!found) {
            minimum = sample.value;
            maximum = sample.value;
            found = true;
        } else {
            minimum = fmin(minimum, sample.value);
            maximum = fmax(maximum, sample.value);
        }
    }

    if (!found) {
        const double firstRange =
            graphMetric == GraphMetric::ChipTemperature
                ? displayTemperature(metric.ranges[0])
                : metric.ranges[0];
        minimum = metric.bipolar
                      ? -firstRange
                      : (graphMetric == GraphMetric::ChipTemperature &&
                                 deviceSettings.fahrenheit
                             ? 32.0
                             : 0.0);
        maximum = firstRange;
    } else if (metric.bipolar) {
        double magnitude = fmax(fabs(minimum), fabs(maximum));
        if (magnitude < 1.0e-9) {
            magnitude = metric.ranges[0];
        }
        minimum = -magnitude * 1.1;
        maximum = magnitude * 1.1;
    } else {
        double range = maximum - minimum;
        if (range < 1.0e-9) {
            range = fmax(fabs(maximum) * 0.1, metric.ranges[0] * 0.01);
        } else {
            range *= 0.1;
        }
        const bool zeroBased =
            graphMetric == GraphMetric::Voltage || graphMetric == GraphMetric::Energy;
        minimum = zeroBased ? fmax(0, minimum - range) : minimum - range;
        maximum += range;
        if (maximum - minimum < 1.0e-9) {
            maximum = minimum + metric.ranges[0] * 0.1;
        }
    }
}

void drawGraphScreen() {
    auto& display = M5Cardputer.Display;
    constexpr int plotX = 38;
    constexpr int plotY = 28;
    constexpr int plotWidth = 194;
    constexpr int plotHeight = 65;
    const uint32_t now = millis();
    const uint32_t spanMs = kGraphTimeSpansSeconds[graphTimebaseIndex] * 1000;
    const uint32_t elapsed = now - graphStartedAt;
    const uint32_t windowStart = elapsed > spanMs ? now - spanMs : graphStartedAt;
    const GraphMetricInfo& metric =
        kGraphMetrics[static_cast<size_t>(graphMetric)];
    const uint16_t gridColor = display.color565(35, 55, 70);

    display.fillScreen(BLACK);
    display.setTextSize(1);
    display.setTextColor(CYAN);
    display.setCursor(5, 3);
    display.printf("%s [%s]", metric.name,
                   graphMetricUnit(static_cast<size_t>(graphMetric)));

    display.setCursor(155, 3);
    if (graphStorageError) {
        display.setTextColor(RED);
        display.print("NVS SAVE ERR");
    } else if (!moduleFound) {
        display.setTextColor(RED);
        display.print("NO SENSOR");
    } else if (graphReadError) {
        display.setTextColor(RED);
        display.print("READ ERROR");
    } else if (graphUncalibrated) {
        display.setTextColor(YELLOW);
        display.print("UNCAL");
    } else if (graphLatestValid) {
        display.setTextColor(WHITE);
        display.printf("%.4g %s", graphLatestValue,
                       graphMetricUnit(static_cast<size_t>(graphMetric)));
    } else {
        display.setTextColor(LIGHTGREY);
        display.print("WAITING");
    }

    display.setTextColor(LIGHTGREY);
    display.setCursor(5, 16);
    display.printf("TIME %us  RATE %uHz TARGET",
                   static_cast<unsigned>(kGraphTimeSpansSeconds[graphTimebaseIndex]),
                   static_cast<unsigned>(1000 /
                                         kGraphRefreshIntervalsMs[graphRefreshIndex]));
    display.setTextColor(DARKGREY);
    display.setCursor(187, 16);
    display.print(graphRangeIndex == 0 ? "AUTO" : "MANUAL");

    double minimum = 0;
    double maximum = 0;
    getGraphRange(now, minimum, maximum);
    display.setTextColor(LIGHTGREY);
    display.setCursor(1, plotY - 1);
    display.printf("%.3g", maximum);
    display.setCursor(1, plotY + plotHeight - 7);
    display.printf("%.3g", minimum);

    display.drawRect(plotX, plotY, plotWidth, plotHeight, DARKGREY);
    for (int division = 1; division < 4; ++division) {
        const int x = plotX + (plotWidth * division) / 4;
        display.drawFastVLine(x, plotY + 1, plotHeight - 2, gridColor);
    }
    display.drawFastHLine(plotX + 1, plotY + plotHeight / 2,
                          plotWidth - 2, gridColor);

    display.setTextColor(DARKGREY);
    display.setCursor(plotX, 98);
    display.print("0s");
    display.setCursor(plotX + plotWidth / 2 - 7, 98);
    display.printf("%us", static_cast<unsigned>(
                              kGraphTimeSpansSeconds[graphTimebaseIndex] / 2));
    display.setCursor(plotX + plotWidth - 18, 98);
    display.printf("%us", static_cast<unsigned>(
                              kGraphTimeSpansSeconds[graphTimebaseIndex]));

    if (moduleFound) {
        const int top = plotY + 2;
        const int bottom = plotY + plotHeight - 3;
        const double valueRange = maximum - minimum;
        const size_t oldest =
            (graphSampleNext + kGraphSampleCapacity - graphSampleCount) %
            kGraphSampleCapacity;
        constexpr int plotDataWidth = plotWidth - 2;
        static double columnMinimum[plotDataWidth];
        static double columnMaximum[plotDataWidth];
        static bool columnHasData[plotDataWidth];
        for (int column = 0; column < plotDataWidth; ++column) {
            columnHasData[column] = false;
        }

        for (size_t i = 0; i < graphSampleCount; ++i) {
            const GraphSample& sample =
                graphSamples[(oldest + i) % kGraphSampleCapacity];
            if (static_cast<int32_t>(sample.timestamp - windowStart) < 0 ||
                static_cast<int32_t>(now - sample.timestamp) < 0) {
                continue;
            }

            const uint32_t sampleOffset = sample.timestamp - windowStart;
            int column = static_cast<int>(
                (static_cast<uint64_t>(sampleOffset) * plotDataWidth) / spanMs);
            if (column >= plotDataWidth) {
                column = plotDataWidth - 1;
            }
            if (!columnHasData[column]) {
                columnMinimum[column] = sample.value;
                columnMaximum[column] = sample.value;
                columnHasData[column] = true;
            } else {
                columnMinimum[column] =
                    fmin(columnMinimum[column], sample.value);
                columnMaximum[column] =
                    fmax(columnMaximum[column], sample.value);
            }
        }

        bool havePrevious = false;
        int previousX = 0;
        int previousY = 0;
        const uint16_t traceColor = display.color565(55, 240, 150);
        for (int column = 0; column < plotDataWidth; ++column) {
            if (!columnHasData[column]) {
                continue;
            }
            const double normalizedMin =
                (columnMinimum[column] - minimum) / valueRange;
            const double normalizedMax =
                (columnMaximum[column] - minimum) / valueRange;
            int yMinimum =
                bottom - static_cast<int>(normalizedMax * (bottom - top));
            int yMaximum =
                bottom - static_cast<int>(normalizedMin * (bottom - top));
            yMinimum = yMinimum < top ? top : (yMinimum > bottom ? bottom : yMinimum);
            yMaximum = yMaximum < top ? top : (yMaximum > bottom ? bottom : yMaximum);
            const int x = plotX + 1 + column;
            const int centerY = (yMinimum + yMaximum) / 2;
            display.drawFastVLine(x, yMinimum, yMaximum - yMinimum + 1, traceColor);
            if (havePrevious) {
                display.drawLine(previousX, previousY, x, centerY, traceColor);
            }
            previousX = x;
            previousY = centerY;
            havePrevious = true;
        }
    } else {
        display.setTextColor(RED);
        display.setCursor(94, plotY + plotHeight / 2 - 3);
        display.print("INA228 NOT FOUND");
    }

    display.setTextColor(LIGHTGREY);
    display.setCursor(5, 116);
    display.print("UP/DOWN SIGNAL  ENTER SETUP  BACK");
    graphLastDrawAt = millis();
}

void drawGraphSettings() {
    auto& display = M5Cardputer.Display;
    display.fillScreen(BLACK);
    display.setTextSize(1);
    display.setTextColor(WHITE);
    display.setCursor(8, 6);
    display.print("GRAPH SETUP");
    display.drawFastHLine(8, 20, display.width() - 16, DARKGREY);

    for (size_t row = 0; row < 4; ++row) {
        const int y = 31 + static_cast<int>(row) * 18;
        if (row == graphSelectedSetting) {
            display.fillRect(6, y - 2, display.width() - 12, 15, BLUE);
            display.setTextColor(WHITE);
        } else {
            display.setTextColor(LIGHTGREY);
        }
        display.setCursor(12, y);
        switch (row) {
            case 0:
                display.print("Signal");
                display.setCursor(108, y);
                display.print(kGraphMetrics[static_cast<size_t>(graphMetric)].name);
                break;
            case 1:
                display.print("Timebase");
                display.setCursor(108, y);
                display.printf("%u s",
                               static_cast<unsigned>(
                                   kGraphTimeSpansSeconds[graphTimebaseIndex]));
                break;
            case 2:
                display.print("Y range");
                display.setCursor(108, y);
                if (graphRangeIndex == 0) {
                    display.print("AUTO");
                } else {
                    const GraphMetricInfo& metric =
                        kGraphMetrics[static_cast<size_t>(graphMetric)];
                    display.printf(
                        "%g %s",
                        graphMetric == GraphMetric::ChipTemperature
                            ? displayTemperature(
                                  metric.ranges[graphRangeIndex - 1])
                            : metric.ranges[graphRangeIndex - 1],
                        graphMetricUnit(static_cast<size_t>(graphMetric)));
                }
                break;
            default:
                display.print("Refresh");
                display.setCursor(108, y);
                display.printf("%u Hz target",
                               static_cast<unsigned>(
                                   1000 / kGraphRefreshIntervalsMs[graphRefreshIndex]));
                break;
        }
    }

    display.setTextColor(DARKGREY);
    if (graphStorageError) {
        display.setTextColor(RED);
        display.setCursor(8, 98);
        display.print("NVS SAVE ERROR");
    }
    display.setTextColor(DARKGREY);
    display.setCursor(8, 108);
    display.print("UP/DOWN SELECT  LEFT/RIGHT CHANGE");
    display.setCursor(8, 121);
    display.print("ENTER DONE  BACK HOME");
}

void changeGraphSetting(int direction) {
    switch (graphSelectedSetting) {
        case 0: {
            int metric = static_cast<int>(graphMetric) + direction;
            if (metric < 0) {
                metric = static_cast<int>(kGraphMetricCount) - 1;
            } else if (metric >= static_cast<int>(kGraphMetricCount)) {
                metric = 0;
            }
            selectGraphMetric(static_cast<GraphMetric>(metric));
            return;
        }
        case 1:
            if (direction < 0 && graphTimebaseIndex > 0) {
                --graphTimebaseIndex;
            } else if (direction > 0 &&
                       graphTimebaseIndex + 1 <
                           sizeof(kGraphTimeSpansSeconds) /
                               sizeof(kGraphTimeSpansSeconds[0])) {
                ++graphTimebaseIndex;
            }
            break;
        case 2:
            if (direction < 0 && graphRangeIndex > 0) {
                --graphRangeIndex;
            } else if (direction > 0 && graphRangeIndex + 1 < kGraphRangeCount) {
                ++graphRangeIndex;
            }
            break;
        case 3:
            if (direction < 0 && graphRefreshIndex > 0) {
                --graphRefreshIndex;
            } else if (direction > 0 &&
                       graphRefreshIndex + 1 <
                           sizeof(kGraphRefreshIntervalsMs) /
                               sizeof(kGraphRefreshIntervalsMs[0])) {
                ++graphRefreshIndex;
            }
            break;
        default:
            return;
    }
    resetGraphHistory();
    persistGraphSettings();
}

const char* batteryChemistryName(BatteryChemistry chemistry) {
    switch (chemistry) {
        case BatteryChemistry::LiIon:
            return "LI-ION";
        case BatteryChemistry::LiFePO4:
            return "LIFEPO4";
        case BatteryChemistry::LeadAcid:
            return "LEAD-ACID";
        case BatteryChemistry::NiMH:
            return "NIMH";
        case BatteryChemistry::Custom:
        default:
            return "CUSTOM";
    }
}

bool isBatteryProfileValid(const BatteryProfile& profile) {
    return static_cast<uint8_t>(profile.chemistry) <=
               static_cast<uint8_t>(BatteryChemistry::NiMH) &&
           profile.cellsInSeries >= 1 && profile.cellsInSeries <= 24 &&
           isfinite(profile.capacityAh) && profile.capacityAh >= 0.01f &&
           profile.capacityAh <= 100000.0f &&
           isfinite(profile.fullCellVoltage) && profile.fullCellVoltage > 0 &&
           profile.fullCellVoltage <= 6.0f &&
           isfinite(profile.cutoffCellVoltage) &&
           profile.cutoffCellVoltage > 0 &&
           profile.cutoffCellVoltage < profile.fullCellVoltage &&
           profile.fullCellVoltage * profile.cellsInSeries <= 85.0f &&
           isfinite(profile.initialSocPct) && profile.initialSocPct >= 0 &&
           profile.initialSocPct <= 100;
}

uint32_t batteryProfileId(const BatteryProfile& profile) {
    uint32_t hash = 2166136261u;
    const uint32_t fields[] = {
        static_cast<uint32_t>(profile.chemistry),
        profile.cellsInSeries,
        static_cast<uint32_t>(lroundf(profile.capacityAh * 1000.0f)),
    };
    for (uint32_t field : fields) {
        for (uint8_t byte = 0; byte < sizeof(field); ++byte) {
            hash = (hash ^ static_cast<uint8_t>(field >> (byte * 8))) *
                   16777619u;
        }
    }
    return hash;
}

void applyBatteryChemistryDefaults(BatteryProfile& profile) {
    switch (profile.chemistry) {
        case BatteryChemistry::LiIon:
            profile.fullCellVoltage = 4.2f;
            profile.cutoffCellVoltage = 3.0f;
            break;
        case BatteryChemistry::LiFePO4:
            profile.fullCellVoltage = 3.65f;
            profile.cutoffCellVoltage = 2.5f;
            break;
        case BatteryChemistry::LeadAcid:
            profile.fullCellVoltage = 2.4f;
            profile.cutoffCellVoltage = 1.75f;
            break;
        case BatteryChemistry::NiMH:
            profile.fullCellVoltage = 1.45f;
            profile.cutoffCellVoltage = 1.0f;
            break;
        case BatteryChemistry::Custom:
        default:
            break;
    }
}

void resetBatterySession() {
    batterySession = {0, 0, 0, 0, 1.0e9f, -1.0e9f,
                      batteryProfileConfigured ? batteryProfile.initialSocPct
                                               : 100.0f,
                      batteryProfileConfigured
                          ? batteryProfileId(batteryProfile)
                          : 0};
    batteryHasPreviousSample = false;
    batteryCurrentHistoryCount = 0;
    batteryCurrentHistoryNext = 0;
    batteryAverageCurrent = 0;
    batteryTestActive = false;
    batteryTestStoppedAtCutoff = false;
    batteryTestStartedAtFull = false;
    batteryTestCapacityAh = 0;
    batteryTestEnergyWh = 0;
    batteryTestMessage = "";
    batteryCutoffSamples = 0;
}

bool writeBatteryStorage(bool includeProfile) {
    if (!batteryPreferences.begin("vasyabatt", false)) {
        batteryStorageError = true;
        return false;
    }

    bool saved = true;
    if (includeProfile) {
        saved = batteryPreferences.putUChar(
                    "chem", static_cast<uint8_t>(batteryProfile.chemistry)) == 1 &&
                saved;
        saved = batteryPreferences.putUChar(
                    "cells", batteryProfile.cellsInSeries) == 1 &&
                saved;
        saved = batteryPreferences.putFloat("capacity", batteryProfile.capacityAh) ==
                    sizeof(float) &&
                saved;
        saved = batteryPreferences.putFloat("fullv",
                                             batteryProfile.fullCellVoltage) ==
                    sizeof(float) &&
                saved;
        saved = batteryPreferences.putFloat("cutoff",
                                             batteryProfile.cutoffCellVoltage) ==
                    sizeof(float) &&
                saved;
        saved = batteryPreferences.putFloat("startsoc",
                                             batteryProfile.initialSocPct) ==
                    sizeof(float) &&
                saved;
        saved = batteryPreferences.putBool(
                    "polarity", batteryProfile.positiveCurrentIsCharge) == 1 &&
                saved;
        saved = batteryPreferences.putBool(
                    "configured", batteryProfileConfigured) == 1 &&
                saved;
    }

    saved = batteryPreferences.putBytes("session", &batterySession,
                                        sizeof(batterySession)) ==
                sizeof(batterySession) &&
            saved;
    saved = batteryPreferences.putBytes("history", batteryHistory,
                                        sizeof(batteryHistory)) ==
                sizeof(batteryHistory) &&
            saved;
    saved = batteryPreferences.putUInt("historyCount",
                                       static_cast<uint32_t>(batteryHistoryCount)) ==
                sizeof(uint32_t) &&
            saved;
    saved = batteryPreferences.putUInt("historyNext",
                                       static_cast<uint32_t>(batteryHistoryNext)) ==
                sizeof(uint32_t) &&
            saved;
    saved = batteryPreferences.putUInt("testCount", batteryTotalTests) ==
                sizeof(uint32_t) &&
            saved;
    batteryPreferences.end();

    batteryStorageError = !saved;
    batteryLastSaveAt = millis();
    return saved;
}

void loadBatteryStorage() {
    if (!batteryPreferences.begin("vasyabatt", false)) {
        batteryStorageError = true;
        return;
    }

    uint8_t chemistry = batteryPreferences.getUChar("chem", 0);
    if (chemistry > static_cast<uint8_t>(BatteryChemistry::NiMH)) {
        chemistry = static_cast<uint8_t>(BatteryChemistry::Custom);
    }
    batteryProfile.chemistry = static_cast<BatteryChemistry>(chemistry);
    batteryProfile.cellsInSeries = batteryPreferences.getUChar("cells", 0);
    batteryProfile.capacityAh = batteryPreferences.getFloat("capacity", 0);
    batteryProfile.fullCellVoltage = batteryPreferences.getFloat("fullv", 0);
    batteryProfile.cutoffCellVoltage = batteryPreferences.getFloat("cutoff", 0);
    batteryProfile.initialSocPct = batteryPreferences.getFloat("startsoc", 100);
    batteryProfile.positiveCurrentIsCharge =
        batteryPreferences.getBool("polarity", true);
    batteryProfileConfigured =
        batteryPreferences.getBool("configured", false) &&
        isBatteryProfileValid(batteryProfile);

    const bool sessionAvailable =
        batteryPreferences.getBytesLength("session") == sizeof(batterySession) &&
        batteryPreferences.getBytes("session", &batterySession,
                                    sizeof(batterySession)) ==
            sizeof(batterySession);
    if (!sessionAvailable ||
        (batteryProfileConfigured &&
         batterySession.profileId != batteryProfileId(batteryProfile))) {
        resetBatterySession();
    }

    const bool historyAvailable =
        batteryPreferences.getBytesLength("history") == sizeof(batteryHistory) &&
        batteryPreferences.getBytes("history", batteryHistory,
                                    sizeof(batteryHistory)) ==
            sizeof(batteryHistory);
    if (historyAvailable) {
        batteryHistoryCount = batteryPreferences.getUInt("historyCount", 0);
        if (batteryHistoryCount > kBatteryHistoryCapacity) {
            batteryHistoryCount = kBatteryHistoryCapacity;
        }
        batteryHistoryNext = batteryPreferences.getUInt("historyNext", 0);
        if (batteryHistoryNext >= kBatteryHistoryCapacity) {
            batteryHistoryNext = 0;
        }
    } else {
        batteryHistoryCount = 0;
        batteryHistoryNext = 0;
    }
    batteryTotalTests = batteryPreferences.getUInt("testCount", 0);
    batteryPreferences.end();
    batteryStorageError = false;
}

void integrateSigned(double first, double second, double hours,
                     double& positive, double& negative) {
    if (first >= 0 && second >= 0) {
        positive += (first + second) * 0.5 * hours;
    } else if (first <= 0 && second <= 0) {
        negative += (-first - second) * 0.5 * hours;
    } else {
        const double firstFraction =
            fabs(first) / (fabs(first) + fabs(second));
        const double firstArea = fabs(first) * firstFraction * hours * 0.5;
        const double secondArea =
            fabs(second) * (1.0 - firstFraction) * hours * 0.5;
        if (first > 0) {
            positive += firstArea;
            negative += secondArea;
        } else {
            negative += firstArea;
            positive += secondArea;
        }
    }
}

void updateBatteryAverageCurrent(uint32_t now, double current) {
    batteryCurrentHistory[batteryCurrentHistoryNext] = {
        now, static_cast<float>(current)};
    batteryCurrentHistoryNext =
        (batteryCurrentHistoryNext + 1) % kBatteryCurrentHistoryCapacity;
    if (batteryCurrentHistoryCount < kBatteryCurrentHistoryCapacity) {
        ++batteryCurrentHistoryCount;
    }

    double total = 0;
    size_t count = 0;
    const size_t oldest =
        (batteryCurrentHistoryNext + kBatteryCurrentHistoryCapacity -
         batteryCurrentHistoryCount) %
        kBatteryCurrentHistoryCapacity;
    for (size_t i = 0; i < batteryCurrentHistoryCount; ++i) {
        const BatteryCurrentSample& sample =
            batteryCurrentHistory[(oldest + i) % kBatteryCurrentHistoryCapacity];
        if (static_cast<uint32_t>(now - sample.timestamp) <= 30000) {
            total += sample.current;
            ++count;
        }
    }
    batteryAverageCurrent = count ? total / count : 0;
}

bool getLastCapacityHealth(double& health) {
    if (!batteryProfileConfigured || batteryProfile.capacityAh <= 0) {
        return false;
    }
    const uint32_t activeProfileId = batteryProfileId(batteryProfile);
    for (size_t i = 0; i < batteryHistoryCount; ++i) {
        const size_t index =
            (batteryHistoryNext + kBatteryHistoryCapacity - 1 - i) %
            kBatteryHistoryCapacity;
        const BatteryCycleRecord& record = batteryHistory[index];
        const double currentCutoffVoltage =
            batteryProfile.cutoffCellVoltage * batteryProfile.cellsInSeries;
        if (record.cutoffReached && record.startedAtFull &&
            record.profileId == activeProfileId &&
            fabs(record.cutoffVoltage - currentCutoffVoltage) < 0.01 &&
            record.ratedCapacityAh > 0) {
            health = 100.0 * record.capacityAh / record.ratedCapacityAh;
            return true;
        }
    }
    return false;
}

void finishBatteryTest(bool cutoffReached) {
    if (!batteryTestActive) {
        return;
    }

    batteryTestActive = false;
    batteryTestStoppedAtCutoff = cutoffReached;
    batteryTestMessage = cutoffReached ? "CUTOFF - REMOVE LOAD" : "TEST STOPPED";
    ++batteryTotalTests;
    batteryHistory[batteryHistoryNext] = {
        batteryTotalTests,
        batteryProfileId(batteryProfile),
        batteryProfile.capacityAh,
        batteryProfile.cutoffCellVoltage * batteryProfile.cellsInSeries,
        batteryTestCapacityAh,
        batteryTestEnergyWh,
        static_cast<uint32_t>((millis() - batteryTestStartedAt) / 1000),
        static_cast<uint8_t>(cutoffReached),
        static_cast<uint8_t>(batteryProfile.chemistry),
        batteryProfile.cellsInSeries,
        static_cast<uint8_t>(batteryTestStartedAtFull)};
    batteryHistoryNext = (batteryHistoryNext + 1) % kBatteryHistoryCapacity;
    if (batteryHistoryCount < kBatteryHistoryCapacity) {
        ++batteryHistoryCount;
    }
    writeBatteryStorage(false);
}

void sampleBattery() {
    uint64_t busRaw = 0;
    uint64_t config = 0;
    double currentLsb = 0;
    double rawCurrent = 0;
    if (!moduleFound ||
        !readRegister(moduleAddress, 0x05, 3, busRaw) ||
        !readGraphCalibration(config, currentLsb) ||
        !readGraphCurrent(config, currentLsb, rawCurrent)) {
        batteryReadError = true;
        batteryLastSampleAt = millis();
        batteryHasPreviousSample = false;
        if (batteryTestActive) {
            finishBatteryTest(false);
            batteryTestMessage = "TEST ABORT - READ ERROR";
        }
        return;
    }

    batteryReadError = false;
    const uint32_t now = millis();
    const double voltage = calibrateVoltage(static_cast<double>(busRaw >> 4) *
                                             195.3125e-6);
    const double current = batteryProfile.positiveCurrentIsCharge
                               ? rawCurrent
                               : -rawCurrent;
    batteryLatestVoltage = voltage;
    batteryLatestCurrent = current;
    batterySession.minVoltage =
        fmin(batterySession.minVoltage, static_cast<float>(voltage));
    batterySession.maxVoltage =
        fmax(batterySession.maxVoltage, static_cast<float>(voltage));
    updateBatteryAverageCurrent(now, current);

    if (batteryHasPreviousSample) {
        const uint32_t elapsedMs = now - batteryLastSampleAt;
        if (elapsedMs > 0 && elapsedMs <= 1000) {
            const double elapsedHours = elapsedMs / 3600000.0;
            double chargeIn = 0;
            double chargeOut = 0;
            double energyIn = 0;
            double energyOut = 0;
            integrateSigned(batteryPreviousCurrent, current, elapsedHours,
                            chargeIn, chargeOut);
            integrateSigned(batteryPreviousVoltage * batteryPreviousCurrent,
                            voltage * current, elapsedHours, energyIn, energyOut);
            batterySession.chargeInAh += static_cast<float>(chargeIn);
            batterySession.chargeOutAh += static_cast<float>(chargeOut);
            batterySession.energyInWh += static_cast<float>(energyIn);
            batterySession.energyOutWh += static_cast<float>(energyOut);
            if (batteryTestActive) {
                batteryTestCapacityAh += static_cast<float>(chargeOut);
                batteryTestEnergyWh += static_cast<float>(energyOut);
            }
        }
    }

    batteryPreviousVoltage = voltage;
    batteryPreviousCurrent = current;
    batteryLastSampleAt = now;
    batteryHasPreviousSample = true;

    if (batteryTestActive && batteryProfileConfigured) {
        const double cutoffVoltage =
            batteryProfile.cutoffCellVoltage * batteryProfile.cellsInSeries;
        if (voltage <= cutoffVoltage) {
            if (batteryCutoffSamples < 3) {
                ++batteryCutoffSamples;
            }
        } else {
            batteryCutoffSamples = 0;
        }
        if (batteryCutoffSamples >= 3) {
            finishBatteryTest(true);
        }
    }
}

void resetBatteryMeasurement() {
    if (batteryTestActive) {
        batteryTestMessage = "STOP TEST FIRST";
        return;
    }
    resetBatterySession();
    if (batteryLatestVoltage > 0) {
        batterySession.minVoltage = static_cast<float>(batteryLatestVoltage);
        batterySession.maxVoltage = static_cast<float>(batteryLatestVoltage);
    }
    writeBatteryStorage(false);
}

void startBatteryTest() {
    if (!batteryProfileConfigured) {
        batteryTestMessage = "SET PROFILE FIRST";
        return;
    }
    if (!moduleFound || batteryReadError) {
        batteryTestMessage = "INA228 NOT READY";
        return;
    }
    if (batteryLatestVoltage <=
        batteryProfile.cutoffCellVoltage * batteryProfile.cellsInSeries) {
        batteryTestMessage = "VOLTAGE BELOW CUTOFF";
        return;
    }
    if (batteryTestActive) {
        finishBatteryTest(false);
        return;
    }
    batteryTestCapacityAh = 0;
    batteryTestEnergyWh = 0;
    batteryCutoffSamples = 0;
    batteryTestStartedAt = millis();
    batteryTestActive = true;
    batteryTestStoppedAtCutoff = false;
    const double soc = batteryProfile.capacityAh > 0
                           ? batterySession.startSocPct +
                                 100.0 * (batterySession.chargeInAh -
                                          batterySession.chargeOutAh) /
                                     batteryProfile.capacityAh
                           : 0;
    batteryTestStartedAtFull = soc >= 99.0;
    batteryTestMessage = batteryTestStartedAtFull
                             ? "TEST RUNNING"
                             : "TEST RUNNING - SOC NOT FULL";
}

void formatBatteryEta(double hours, char* output, size_t outputSize) {
    if (!isfinite(hours) || hours < 0 || hours > 9999) {
        snprintf(output, outputSize, "--:--");
        return;
    }
    const uint32_t minutes = static_cast<uint32_t>(hours * 60);
    if (minutes >= 6000) {
        snprintf(output, outputSize, "99h+");
    } else {
        snprintf(output, outputSize, "%02u:%02u",
                 static_cast<unsigned>(minutes / 60),
                 static_cast<unsigned>(minutes % 60));
    }
}

void drawBatteryScreen() {
    auto& display = M5Cardputer.Display;
    display.fillScreen(BLACK);
    display.setTextSize(1);
    display.setTextColor(CYAN);
    display.setCursor(5, 3);
    if (batteryProfileConfigured) {
        display.printf("BATTERY %s %uS",
                       batteryChemistryName(batteryProfile.chemistry),
                       batteryProfile.cellsInSeries);
    } else {
        display.print("BATTERY - PROFILE NOT SET");
    }
    const double fullVoltage =
        batteryProfileConfigured
            ? batteryProfile.fullCellVoltage * batteryProfile.cellsInSeries
            : 0;
    const double cutoffVoltage =
        batteryProfileConfigured
            ? batteryProfile.cutoffCellVoltage * batteryProfile.cellsInSeries
            : 0;
    const bool lowVoltage =
        batteryProfileConfigured && !batteryReadError && moduleFound &&
        batteryLatestVoltage <= cutoffVoltage;
    const bool fullVoltageReached =
        batteryProfileConfigured && !batteryReadError && moduleFound &&
        batteryLatestVoltage >= fullVoltage;
    display.setTextColor(batteryReadError || !moduleFound || lowVoltage
                             ? RED
                             : (fullVoltageReached ? YELLOW : LIGHTGREY));
    display.setCursor(177, 3);
    display.print(!moduleFound
                      ? "NO SENSOR"
                      : (batteryReadError
                             ? "READ ERROR"
                             : (lowVoltage
                                    ? "LOW VOLT"
                                    : (fullVoltageReached ? "FULL VOLT" : "LIVE"))));
    display.drawFastHLine(5, 14, display.width() - 10, DARKGREY);

    display.setTextColor(WHITE);
    display.setCursor(5, 19);
    if (moduleFound && !batteryReadError) {
        display.printf("V %.3f V  I %+.3f A", batteryLatestVoltage,
                       batteryLatestCurrent);
    } else {
        display.print("V --  I --");
    }
    display.setCursor(5, 31);
    if (fabs(batteryAverageCurrent) < 0.005) {
        display.printf("STATE IDLE  P %+.2f W",
                       batteryLatestVoltage * batteryLatestCurrent);
    } else {
        display.printf("STATE %s  P %+.2f W",
                       batteryAverageCurrent > 0 ? "CHARGING" : "DISCHARGING",
                       batteryLatestVoltage * batteryLatestCurrent);
    }

    display.setTextColor(LIGHTGREY);
    display.setCursor(5, 43);
    display.printf("IN  %.4g Ah  %.4g Wh", batterySession.chargeInAh,
                   batterySession.energyInWh);
    display.setCursor(5, 55);
    display.printf("OUT %.4g Ah  %.4g Wh", batterySession.chargeOutAh,
                   batterySession.energyOutWh);

    display.setCursor(5, 67);
    if (batteryProfileConfigured) {
        double soc = batterySession.startSocPct +
                     100.0 * (batterySession.chargeInAh -
                              batterySession.chargeOutAh) /
                         batteryProfile.capacityAh;
        soc = fmax(0, fmin(100, soc));
        const double remainingAh =
            batteryProfile.capacityAh * soc / 100.0;
        const double currentMagnitude = fabs(batteryAverageCurrent);
        if (currentMagnitude < 0.005) {
            display.printf("SOC %.1f%%  ETA --", soc);
        } else {
            char eta[8];
            formatBatteryEta(batteryAverageCurrent > 0
                                 ? (batteryProfile.capacityAh - remainingAh) /
                                       currentMagnitude
                                 : remainingAh / currentMagnitude,
                             eta, sizeof(eta));
            display.printf("SOC %.1f%%  ETA %s %s", soc,
                           batteryAverageCurrent > 0 ? "FULL" : "EMPTY", eta);
        }
    } else {
        display.print("SOC --  ETA --");
    }

    display.setCursor(5, 79);
    if (batterySession.minVoltage < 1.0e8f) {
        display.printf("MIN %.2f MAX %.2f",
                       static_cast<double>(batterySession.minVoltage),
                       static_cast<double>(batterySession.maxVoltage));
    } else {
        display.print("V MIN --  MAX --");
    }
    if (batteryProfileConfigured) {
        display.printf(" F/C %.2f/%.2f", fullVoltage, cutoffVoltage);
    }

    display.setCursor(5, 91);
    if (batteryTestActive) {
        display.setTextColor(YELLOW);
        if (batteryTestStartedAtFull) {
            display.printf("TEST RUN %.4g Ah  %.4g Wh",
                           batteryTestCapacityAh, batteryTestEnergyWh);
        } else {
            display.printf("TEST NOT FULL %.4g Ah", batteryTestCapacityAh);
        }
    } else {
        display.setTextColor(batteryTestStoppedAtCutoff ? RED : LIGHTGREY);
        if (batteryTestMessage[0]) {
            display.print(batteryTestMessage);
        } else if (batteryHistoryCount) {
            const size_t last =
                (batteryHistoryNext + kBatteryHistoryCapacity - 1) %
                kBatteryHistoryCapacity;
            display.printf("LAST TEST %.4g Ah %s",
                           batteryHistory[last].capacityAh,
                           batteryHistory[last].cutoffReached ? "CUTOFF" : "STOP");
        } else {
            display.print("TEST READY");
        }
    }

    display.setTextColor(LIGHTGREY);
    display.setCursor(5, 103);
    double health = 0;
    if (getLastCapacityHealth(health)) {
        display.printf("HEALTH %.1f%%  TESTS %lu",
                       health, static_cast<unsigned long>(batteryTotalTests));
    } else {
        display.printf("HEALTH --  TESTS %lu",
                       static_cast<unsigned long>(batteryTotalTests));
    }
    if (batteryStorageError) {
        display.setTextColor(RED);
        display.setCursor(179, 103);
        display.print("NVS ERR");
    }

    display.setTextColor(DARKGREY);
    display.setCursor(5, 116);
    display.print("ENTER PROFILE  H HISTORY");
    display.setCursor(5, 125);
    display.print("T TEST  R RESET  BACK HOME");
}

void drawBatteryHistory() {
    auto& display = M5Cardputer.Display;
    display.fillScreen(BLACK);
    display.setTextSize(1);
    display.setTextColor(WHITE);
    display.setCursor(6, 5);
    display.print("BATTERY TEST HISTORY");
    if (batteryTestStoppedAtCutoff) {
        display.setTextColor(RED);
        display.setCursor(150, 5);
        display.print("REMOVE LOAD");
    }
    display.drawFastHLine(6, 17, display.width() - 12, DARKGREY);
    display.setTextColor(LIGHTGREY);
    if (batteryHistoryCount == 0) {
        display.setCursor(8, 29);
        display.print("No capacity tests recorded");
    }
    const size_t visible = batteryHistoryCount < kBatteryHistoryCapacity
                               ? batteryHistoryCount
                               : kBatteryHistoryCapacity;
    for (size_t row = 0; row < visible; ++row) {
        const size_t index =
            (batteryHistoryNext + kBatteryHistoryCapacity - 1 - row) %
            kBatteryHistoryCapacity;
        const BatteryCycleRecord& record = batteryHistory[index];
        display.setCursor(8, 23 + static_cast<int>(row) * 10);
        display.printf("#%lu %s%uS %.3g/%.3gAh %.3gWh %s",
                       static_cast<unsigned long>(record.sequence),
                       batteryChemistryName(
                           static_cast<BatteryChemistry>(record.chemistry)),
                       record.cellsInSeries, record.capacityAh,
                       record.ratedCapacityAh, record.energyWh,
                       record.cutoffReached ? "CUTOFF" : "STOP");
    }
    double health = 0;
    display.setTextColor(CYAN);
    display.setCursor(8, 106);
    if (getLastCapacityHealth(health)) {
        display.printf("Latest cutoff test health: %.1f%%", health);
    } else {
        display.print("Health needs a cutoff test");
    }
    display.setTextColor(DARKGREY);
    display.setCursor(8, 118);
    display.print("Self-discharge is not measured by the shunt.");
    display.setCursor(8, 126);
    display.print("BACK: BATTERY");
}

void drawBatteryProfile() {
    auto& display = M5Cardputer.Display;
    display.fillScreen(BLACK);
    display.setTextSize(1);
    display.setTextColor(WHITE);
    display.setCursor(6, 4);
    display.print("BATTERY PROFILE");
    display.drawFastHLine(6, 16, display.width() - 12, DARKGREY);

    for (size_t row = 0; row < 8; ++row) {
        const int y = 21 + static_cast<int>(row) * 12;
        if (row == batteryProfileSelection) {
            display.fillRect(4, y - 1, display.width() - 8, 11, BLUE);
            display.setTextColor(WHITE);
        } else {
            display.setTextColor(LIGHTGREY);
        }
        display.setCursor(8, y);
        switch (row) {
            case 0:
                display.print("Chemistry");
                display.setCursor(112, y);
                display.print(batteryChemistryName(batteryProfileDraft.chemistry));
                break;
            case 1:
                display.print("Series cells");
                display.setCursor(112, y);
                display.printf("%u", batteryProfileDraft.cellsInSeries);
                break;
            case 2:
                display.print("Capacity Ah");
                display.setCursor(112, y);
                display.printf("%.3g", batteryProfileDraft.capacityAh);
                break;
            case 3:
                display.print("Full V/cell");
                display.setCursor(112, y);
                display.printf("%.3g", batteryProfileDraft.fullCellVoltage);
                break;
            case 4:
                display.print("Cutoff V/cell");
                display.setCursor(112, y);
                display.printf("%.3g", batteryProfileDraft.cutoffCellVoltage);
                break;
            case 5:
                display.print("Start SOC %");
                display.setCursor(112, y);
                display.printf("%.3g", batteryProfileDraft.initialSocPct);
                break;
            case 6:
                display.print("Positive current");
                display.setCursor(112, y);
                display.print(batteryProfileDraft.positiveCurrentIsCharge
                                  ? "means charge"
                                  : "means discharge");
                break;
            default:
                display.print("SAVE PROFILE");
                break;
        }
        if (batteryProfileEditing && row == batteryProfileSelection) {
            display.fillRect(108, y - 1, display.width() - 112, 11, BLUE);
            display.setTextColor(YELLOW);
            display.setCursor(112, y);
            display.print(batteryEditBuffer);
            display.print("_");
        }
    }

    display.setTextColor(DARKGREY);
    display.setCursor(5, 116);
    display.print(batteryProfileEditing
                      ? "TYPE VALUE  ENTER SAVE  BACK DELETE"
                      : "UP/DOWN SELECT  LEFT/RIGHT CHANGE");
    display.setCursor(5, 126);
    display.print(batteryProfileMessage);
}

bool commitBatteryNumericField() {
    char* end = nullptr;
    const double value = strtod(batteryEditBuffer, &end);
    if (end == batteryEditBuffer || *end != '\0' || !isfinite(value)) {
        batteryProfileMessage = "INVALID NUMBER";
        return false;
    }

    switch (batteryProfileSelection) {
        case 1:
            if (value < 1 || value > 24 || floor(value) != value) {
                batteryProfileMessage = "CELLS MUST BE 1-24";
                return false;
            }
            batteryProfileDraft.cellsInSeries = static_cast<uint8_t>(value);
            break;
        case 2:
            if (value < 0.01 || value > 100000) {
                batteryProfileMessage = "CAPACITY OUT OF RANGE";
                return false;
            }
            batteryProfileDraft.capacityAh = static_cast<float>(value);
            break;
        case 3:
            if (value <= 0 || value > 6) {
                batteryProfileMessage = "FULL VOLTAGE OUT OF RANGE";
                return false;
            }
            batteryProfileDraft.fullCellVoltage = static_cast<float>(value);
            break;
        case 4:
            if (value <= 0 || value > 6) {
                batteryProfileMessage = "CUTOFF OUT OF RANGE";
                return false;
            }
            batteryProfileDraft.cutoffCellVoltage = static_cast<float>(value);
            break;
        case 5:
            if (value < 0 || value > 100) {
                batteryProfileMessage = "SOC MUST BE 0-100";
                return false;
            }
            batteryProfileDraft.initialSocPct = static_cast<float>(value);
            break;
        default:
            batteryProfileMessage = "FIELD IS NOT EDITABLE";
            return false;
    }
    batteryProfileMessage = "";
    return true;
}

void beginBatteryNumericEdit() {
    batteryProfileEditing = true;
    batteryEditLength = 0;
    batteryEditBuffer[0] = '\0';
    batteryProfileMessage = "";
}

void handleBatteryProfileKeys() {
    auto& keyboard = M5Cardputer.Keyboard;
    const auto& keys = keyboard.keysState();
    if (batteryProfileEditing) {
        if (keys.enter) {
            if (commitBatteryNumericField()) {
                batteryProfileEditing = false;
            }
        } else if (keys.del) {
            if (batteryEditLength > 0) {
                batteryEditBuffer[--batteryEditLength] = '\0';
            } else {
                batteryProfileEditing = false;
            }
        } else if (!keys.word.empty() && batteryEditLength + 1 <
                                             sizeof(batteryEditBuffer)) {
            const char input = keys.word[0];
            const bool decimalPoint =
                input == '.' &&
                strchr(batteryEditBuffer, '.') == nullptr;
            if ((input >= '0' && input <= '9') || decimalPoint) {
                batteryEditBuffer[batteryEditLength++] = input;
                batteryEditBuffer[batteryEditLength] = '\0';
            }
        }
        drawBatteryProfile();
        return;
    }

    if (keys.del) {
        batteryProfileEditing = false;
        currentScreen = UiScreen::Battery;
        drawBatteryScreen();
        return;
    }
    if (keyboard.isKeyPressed(';')) {
        if (batteryProfileSelection > 0) {
            --batteryProfileSelection;
        }
        drawBatteryProfile();
    } else if (keyboard.isKeyPressed('.')) {
        if (batteryProfileSelection < 7) {
            ++batteryProfileSelection;
        }
        drawBatteryProfile();
    } else if (keyboard.isKeyPressed(',') ||
               keyboard.isKeyPressed('/')) {
        const int direction = keyboard.isKeyPressed(',') ? -1 : 1;
        if (batteryProfileSelection == 0) {
            int chemistry =
                static_cast<int>(batteryProfileDraft.chemistry) + direction;
            if (chemistry < 0) {
                chemistry = static_cast<int>(BatteryChemistry::NiMH);
            } else if (chemistry > static_cast<int>(BatteryChemistry::NiMH)) {
                chemistry = 0;
            }
            batteryProfileDraft.chemistry =
                static_cast<BatteryChemistry>(chemistry);
            applyBatteryChemistryDefaults(batteryProfileDraft);
        } else if (batteryProfileSelection == 6) {
            batteryProfileDraft.positiveCurrentIsCharge =
                !batteryProfileDraft.positiveCurrentIsCharge;
        }
        drawBatteryProfile();
    } else if (keys.enter) {
        if (batteryProfileSelection >= 1 && batteryProfileSelection <= 5) {
            beginBatteryNumericEdit();
            drawBatteryProfile();
        } else if (batteryProfileSelection == 7) {
            if (batteryTestActive) {
                batteryProfileMessage = "STOP TEST FIRST";
            } else if (!isBatteryProfileValid(batteryProfileDraft)) {
                batteryProfileMessage =
                    batteryProfileDraft.cellsInSeries > 0 &&
                            batteryProfileDraft.fullCellVoltage *
                                    batteryProfileDraft.cellsInSeries >
                                85.0f
                        ? "PACK ABOVE INA228 85V"
                        : "CHECK PROFILE VALUES";
            } else {
                const bool newBattery =
                    !batteryProfileConfigured ||
                    batteryProfileId(batteryProfile) !=
                        batteryProfileId(batteryProfileDraft) ||
                    batteryProfile.initialSocPct !=
                        batteryProfileDraft.initialSocPct ||
                    batteryProfile.positiveCurrentIsCharge !=
                        batteryProfileDraft.positiveCurrentIsCharge;
                batteryProfile = batteryProfileDraft;
                batteryProfileConfigured = true;
                if (newBattery) {
                    resetBatterySession();
                }
                if (!writeBatteryStorage(true)) {
                    batteryProfileMessage = "NVS SAVE ERROR";
                } else {
                    batteryProfileMessage =
                        newBattery ? "SAVED - SESSION RESET" : "PROFILE SAVED";
                }
            }
            drawBatteryProfile();
        }
    }
}

void drawSelectedPage() {
    auto& display = M5Cardputer.Display;
    const MenuPage& page = kPages[selectedPage];

    display.fillScreen(BLACK);
    display.setTextSize(1);
    display.setTextColor(WHITE);
    display.setCursor(8, 8);
    display.print(page.title);
    display.drawFastHLine(8, 24, display.width() - 16, DARKGREY);

    display.setTextColor(LIGHTGREY);
    for (size_t i = 0; i < 4; ++i) {
        display.setCursor(8, 34 + static_cast<int>(i) * 17);
        display.print(page.lines[i]);
    }

    display.setTextColor(YELLOW);
    display.setCursor(8, 104);
    display.print("Status: planned");
    display.setTextColor(DARKGREY);
    display.setCursor(8, display.height() - 10);
    display.print("BACK: HOME");
}

bool initializeSdCard() {
    if (!sdBusStarted) {
        SPI.begin(kSdSpiSckGpio, kSdSpiMisoGpio, kSdSpiMosiGpio, kSdSpiCsGpio);
        sdBusStarted = true;
    }
    if (sdCardReady && SD.cardType() != CARD_NONE) {
        return true;
    }

    SD.end();
    sdCardReady = SD.begin(kSdSpiCsGpio, SPI, 10000000) &&
                  SD.cardType() != CARD_NONE;
    if (!sdCardReady) {
        SD.end();
    }
    return sdCardReady;
}

void resetMinMaxSession() {
    for (size_t i = 0; i < kGraphMetricCount; ++i) {
        minMaxValid[i] = false;
        minMaxMinimum[i] = 0;
        minMaxMaximum[i] = 0;
    }
    minMaxSampleCount = 0;
    minMaxSessionStartedAt = millis();
    minMaxLastSampleAt = 0;
    minMaxMessage[0] = '\0';
}

void beginMinMaxSession() {
    resetMinMaxSession();
    sdCardReady = initializeSdCard();
    if (!sdCardReady) {
        snprintf(minMaxMessage, sizeof(minMaxMessage), "SD CARD NOT READY");
    }
}

void recordMinMaxValue(size_t metricIndex, double value) {
    if (!isfinite(value)) {
        return;
    }
    if (!minMaxValid[metricIndex]) {
        minMaxMinimum[metricIndex] = value;
        minMaxMaximum[metricIndex] = value;
        minMaxValid[metricIndex] = true;
    } else {
        minMaxMinimum[metricIndex] = fmin(minMaxMinimum[metricIndex], value);
        minMaxMaximum[metricIndex] = fmax(minMaxMaximum[metricIndex], value);
    }
}

void sampleMinMax() {
    double values[kGraphMetricCount] = {};
    bool valid[kGraphMetricCount] = {};
    const bool anyValid = readInaMetricSnapshot(values, valid);
    for (size_t i = 0; i < kGraphMetricCount; ++i) {
        if (valid[i]) {
            recordMinMaxValue(i, values[i]);
        }
    }
    if (anyValid) {
        ++minMaxSampleCount;
    }
    minMaxLastSampleAt = millis();
}

void drawMinMaxScreen() {
    auto& display = M5Cardputer.Display;
    display.fillScreen(BLACK);
    display.setTextSize(1);
    display.setTextColor(CYAN);
    display.setCursor(5, 3);
    display.print("MIN/MAX SESSION");
    display.setCursor(170, 3);
    if (!moduleFound) {
        display.setTextColor(RED);
        display.print("NO SENSOR");
    } else if (diagnosticStatus == DiagnosticStatus::ReadError) {
        display.setTextColor(RED);
        display.print("READ ERROR");
    } else {
        display.setTextColor(sdCardReady ? GREEN : YELLOW);
        display.print(sdCardReady ? "SD READY" : "NO SD");
    }
    display.drawFastHLine(5, 14, display.width() - 10, DARKGREY);

    display.setTextColor(LIGHTGREY);
    display.setCursor(5, 18);
    display.print("PARAMETER");
    display.setCursor(90, 18);
    display.print("MIN");
    display.setCursor(166, 18);
    display.print("MAX");
    for (size_t i = 0; i < kGraphMetricCount; ++i) {
        const int y = 30 + static_cast<int>(i) * 10;
        display.setTextColor(LIGHTGREY);
        display.setCursor(5, y);
        display.printf("%-9s", kGraphMetrics[i].name);
        if (minMaxValid[i]) {
            display.setCursor(78, y);
            display.printf("%9.4g", minMaxMinimum[i]);
            display.setCursor(154, y);
            display.printf("%9.4g", minMaxMaximum[i]);
        } else {
            display.setCursor(78, y);
            display.print("---");
            display.setCursor(154, y);
            display.print("---");
        }
        display.setTextColor(DARKGREY);
        display.setCursor(216, y);
        display.print(graphMetricUnit(i));
    }

    display.setTextColor(LIGHTGREY);
    display.setCursor(5, 103);
    display.printf("%lu SAMPLES  %lus  %s",
                   static_cast<unsigned long>(minMaxSampleCount),
                   static_cast<unsigned long>(
                       (millis() - minMaxSessionStartedAt) / 1000),
                   sdCardReady ? "SD OK" : "SD UNAVAILABLE");
    display.setCursor(5, 113);
    if (minMaxMessage[0]) {
        const bool messageSucceeded =
            strncmp(minMaxMessage, "SAVED:", 6) == 0 ||
            strcmp(minMaxMessage, "SESSION RESET") == 0;
        display.setTextColor(messageSucceeded ? GREEN : RED);
        display.print(minMaxMessage);
    }
    display.setTextColor(DARKGREY);
    display.setCursor(5, 124);
    display.print("F SAVE CSV  R RESET  BACK HOME");
}

void drawMinMaxFilename() {
    auto& display = M5Cardputer.Display;
    display.fillScreen(BLACK);
    display.setTextSize(1);
    display.setTextColor(WHITE);
    display.setCursor(5, 5);
    display.print("SAVE MIN/MAX SESSION");
    display.drawFastHLine(5, 18, display.width() - 10, DARKGREY);
    display.setTextColor(LIGHTGREY);
    display.setCursor(8, 34);
    display.print("FILE NAME");
    display.setTextColor(CYAN);
    display.setCursor(8, 51);
    display.print(minMaxFilename);
    display.print("_");
    display.setTextColor(LIGHTGREY);
    display.print(".csv");
    display.setCursor(8, 72);
    display.print("Letters, numbers, - and _ only");
    display.setTextColor(YELLOW);
    display.setCursor(8, 92);
    display.print(minMaxMessage);
    display.setTextColor(DARKGREY);
    display.setCursor(8, 120);
    display.print("ENTER SAVE  BACK DELETE/EXIT");
}

bool writeCsvLine(File& file, const char* line) {
    const size_t length = strlen(line);
    return file.write(reinterpret_cast<const uint8_t*>(line), length) == length &&
           file.write(static_cast<uint8_t>('\n')) == 1;
}

bool saveMinMaxCsv(const char* filename) {
    if (!initializeSdCard()) {
        snprintf(minMaxMessage, sizeof(minMaxMessage), "SD CARD NOT READY");
        return false;
    }
    if (minMaxSampleCount == 0) {
        snprintf(minMaxMessage, sizeof(minMaxMessage), "NO READINGS TO SAVE");
        return false;
    }

    char path[32] = {};
    snprintf(path, sizeof(path), "/%s.csv", filename);
    if (SD.exists(path)) {
        snprintf(minMaxMessage, sizeof(minMaxMessage), "FILE ALREADY EXISTS");
        return false;
    }

    File file = SD.open(path, FILE_WRITE);
    if (!file) {
        snprintf(minMaxMessage, sizeof(minMaxMessage), "FILE OPEN ERROR");
        return false;
    }

    bool saved = writeCsvLine(file, "field,value");
    char line[96] = {};
    snprintf(line, sizeof(line), "session_elapsed_ms,%lu",
             static_cast<unsigned long>(millis() - minMaxSessionStartedAt));
    saved = writeCsvLine(file, line) && saved;
    snprintf(line, sizeof(line), "valid_samples,%lu",
             static_cast<unsigned long>(minMaxSampleCount));
    saved = writeCsvLine(file, line) && saved;
    saved = writeCsvLine(file, "") && saved;
    saved = writeCsvLine(file, "parameter,unit,min,max") && saved;
    for (size_t i = 0; i < kGraphMetricCount; ++i) {
        if (minMaxValid[i]) {
            snprintf(line, sizeof(line), "%s,%s,%.10g,%.10g",
                     kGraphMetrics[i].name, graphMetricUnit(i),
                     minMaxMinimum[i], minMaxMaximum[i]);
        } else {
            snprintf(line, sizeof(line), "%s,%s,,", kGraphMetrics[i].name,
                     graphMetricUnit(i));
        }
        saved = writeCsvLine(file, line) && saved;
    }
    file.flush();
    saved = file.getWriteError() == 0 && saved;
    file.close();
    if (!saved) {
        SD.remove(path);
        snprintf(minMaxMessage, sizeof(minMaxMessage), "SD WRITE ERROR");
        return false;
    }

    snprintf(minMaxMessage, sizeof(minMaxMessage), "SAVED: %.20s.csv", filename);
    return true;
}

void formatAnalyzerDuration(uint32_t durationMs, char* output,
                            size_t outputSize) {
    const uint32_t totalSeconds = durationMs / 1000;
    snprintf(output, outputSize, "%02lu:%02lu:%02lu",
             static_cast<unsigned long>(totalSeconds / 3600),
             static_cast<unsigned long>((totalSeconds / 60) % 60),
             static_cast<unsigned long>(totalSeconds % 60));
}

uint32_t analyzerElapsedMs() {
    return analyzerRunning ? millis() - analyzerSessionStartedAt
                           : analyzerSessionElapsedMs;
}

void resetLoadAnalyzerSession() {
    analyzerRunning = false;
    analyzerHasPreviousSample = false;
    analyzerHasData = false;
    analyzerStartupActive = false;
    analyzerHasStartup = false;
    analyzerStartupStable = false;
    analyzerStartupTimedOut = false;
    analyzerStartupVoltageValid = false;
    analyzerLatestValid = false;
    analyzerSampleCount = 0;
    analyzerSessionElapsedMs = 0;
    analyzerLastSampleAt = 0;
    analyzerPreviousSampleAt = 0;
    analyzerStartupStartedAt = 0;
    analyzerStartupStableSince = 0;
    analyzerStartupSettlingMs = 0;
    analyzerStartupCount = 0;
    analyzerPowerIntegralWs = 0;
    analyzerIntegratedSeconds = 0;
    analyzerEnergyWh = 0;
    analyzerRunningSeconds = 0;
    analyzerStandbyIntegralWs = 0;
    analyzerStandbySeconds = 0;
    analyzerMinimumPower = 0;
    analyzerMaximumPower = 0;
    analyzerPeakCurrent = 0;
    analyzerLatestVoltage = 0;
    analyzerLatestCurrent = 0;
    analyzerLatestPower = 0;
    analyzerPreviousVoltage = 0;
    analyzerPreviousCurrent = 0;
    analyzerPreviousPower = 0;
    analyzerStartupVoltageBefore = 0;
    analyzerStartupMinimumVoltage = 0;
    analyzerStartupPeakCurrent = 0;
    analyzerStartupPeakPower = 0;
}

void sampleLoadAnalyzer() {
    double values[kGraphMetricCount] = {};
    bool valid[kGraphMetricCount] = {};
    readInaMetricSnapshot(values, valid);
    const size_t voltageIndex = static_cast<size_t>(GraphMetric::Voltage);
    const size_t currentIndex = static_cast<size_t>(GraphMetric::Current);
    const size_t powerIndex = static_cast<size_t>(GraphMetric::Power);
    const uint32_t now = millis();
    analyzerLastSampleAt = now;
    if (!valid[voltageIndex] || !valid[currentIndex] || !valid[powerIndex]) {
        analyzerLatestValid = false;
        analyzerHasPreviousSample = false;
        return;
    }

    const double voltage = values[voltageIndex];
    const double current = values[currentIndex];
    const double power = fabs(values[powerIndex]);
    const double currentMagnitude = fabs(current);
    analyzerLatestVoltage = voltage;
    analyzerLatestCurrent = current;
    analyzerLatestPower = power;
    analyzerLatestValid = true;

    if (!analyzerHasData) {
        analyzerMinimumPower = power;
        analyzerMaximumPower = power;
        analyzerPeakCurrent = currentMagnitude;
        analyzerHasData = true;
    } else {
        analyzerMinimumPower = fmin(analyzerMinimumPower, power);
        analyzerMaximumPower = fmax(analyzerMaximumPower, power);
        analyzerPeakCurrent = fmax(analyzerPeakCurrent, currentMagnitude);
    }
    ++analyzerSampleCount;

    if (analyzerHasPreviousSample) {
        const uint32_t deltaMs = now - analyzerPreviousSampleAt;
        if (deltaMs > 0 && deltaMs <= 1000) {
            const double deltaSeconds = deltaMs / 1000.0;
            analyzerPowerIntegralWs +=
                (analyzerPreviousPower + power) * 0.5 * deltaSeconds;
            analyzerIntegratedSeconds += deltaSeconds;
            analyzerEnergyWh = analyzerPowerIntegralWs / 3600.0;
            if (fabs(analyzerPreviousCurrent) > analyzerIdleThresholdA) {
                analyzerRunningSeconds += deltaSeconds;
            } else {
                analyzerStandbyIntegralWs +=
                    analyzerPreviousPower * deltaSeconds;
                analyzerStandbySeconds += deltaSeconds;
            }
        }

        if (!analyzerStartupActive &&
            fabs(analyzerPreviousCurrent) <= analyzerIdleThresholdA &&
            currentMagnitude > analyzerIdleThresholdA) {
            analyzerStartupActive = true;
            analyzerHasStartup = true;
            analyzerStartupStable = false;
            analyzerStartupTimedOut = false;
            analyzerStartupVoltageValid = true;
            analyzerStartupStartedAt = now;
            analyzerStartupStableSince = 0;
            analyzerStartupSettlingMs = 0;
            analyzerStartupVoltageBefore = analyzerPreviousVoltage;
            analyzerStartupMinimumVoltage = voltage;
            analyzerStartupPeakCurrent = currentMagnitude;
            analyzerStartupPeakPower = power;
            ++analyzerStartupCount;
        }
    }

    if (analyzerStartupActive) {
        analyzerStartupPeakCurrent =
            fmax(analyzerStartupPeakCurrent, currentMagnitude);
        analyzerStartupPeakPower = fmax(analyzerStartupPeakPower, power);
        analyzerStartupMinimumVoltage =
            fmin(analyzerStartupMinimumVoltage, voltage);

        const double currentTolerance =
            fmax(analyzerIdleThresholdA * 0.2, 0.02);
        const double powerTolerance = fmax(power * 0.05, 0.1);
        const bool stableSample =
            analyzerHasPreviousSample &&
            now - analyzerStartupStartedAt >= 500 &&
            fabs(current - analyzerPreviousCurrent) <= currentTolerance &&
            fabs(power - analyzerPreviousPower) <= powerTolerance;
        if (stableSample) {
            if (analyzerStartupStableSince == 0) {
                analyzerStartupStableSince = now;
            } else if (now - analyzerStartupStableSince >=
                       kAnalyzerStableDurationMs) {
                analyzerStartupActive = false;
                analyzerStartupStable = true;
                analyzerStartupSettlingMs = now - analyzerStartupStartedAt;
            }
        } else {
            analyzerStartupStableSince = 0;
        }

        if (analyzerStartupActive &&
            now - analyzerStartupStartedAt >= kAnalyzerStartupTimeoutMs) {
            analyzerStartupActive = false;
            analyzerStartupTimedOut = true;
        }
    }

    analyzerPreviousVoltage = voltage;
    analyzerPreviousCurrent = current;
    analyzerPreviousPower = power;
    analyzerPreviousSampleAt = now;
    analyzerHasPreviousSample = true;
}

void drawAnalyzerScreen() {
    auto& display = M5Cardputer.Display;
    display.fillScreen(BLACK);
    display.setTextSize(1);
    display.setTextColor(CYAN);
    display.setCursor(5, 3);
    display.print(analyzerPage == 0 ? "LOAD ANALYZER" : "STARTUP ANALYSIS");
    display.setCursor(171, 3);
    if (!moduleFound) {
        display.setTextColor(RED);
        display.print("NO SENSOR");
    } else if (diagnosticStatus == DiagnosticStatus::ReadError) {
        display.setTextColor(RED);
        display.print("READ ERROR");
    } else {
        display.setTextColor(analyzerRunning ? GREEN : LIGHTGREY);
        display.print(analyzerRunning ? "RUNNING" : (analyzerHasData ? "STOPPED" : "READY"));
    }
    display.drawFastHLine(5, 14, display.width() - 10, DARKGREY);
    display.setTextColor(LIGHTGREY);
    display.setCursor(5, 17);
    display.printf("IDLE CURRENT THRESHOLD %.3g A", analyzerIdleThresholdA);

    if (analyzerPage == 0) {
        char elapsed[16] = {};
        char runtime[16] = {};
        formatAnalyzerDuration(analyzerElapsedMs(), elapsed, sizeof(elapsed));
        formatAnalyzerDuration(
            static_cast<uint32_t>(analyzerRunningSeconds * 1000), runtime,
            sizeof(runtime));
        const double averagePower =
            analyzerIntegratedSeconds > 0
                ? analyzerPowerIntegralWs / analyzerIntegratedSeconds
                : 0;
        const double standbyPower =
            analyzerStandbySeconds > 0
                ? analyzerStandbyIntegralWs / analyzerStandbySeconds
                : 0;
        const double dutyPercent =
            analyzerElapsedMs() > 0
                ? 100.0 * analyzerRunningSeconds /
                      (analyzerElapsedMs() / 1000.0)
                : 0;

        display.setTextColor(LIGHTGREY);
        display.setCursor(5, 28);
        if (analyzerLatestValid) {
            display.printf("I %+.3g A  P %.3g W",
                           analyzerLatestCurrent, analyzerLatestPower);
        } else {
            display.print("I --- A  P --- W");
        }
        display.setCursor(5, 39);
        if (analyzerHasData) {
            display.printf("P MIN %.3g  MAX %.3g W",
                           analyzerMinimumPower, analyzerMaximumPower);
        } else {
            display.print("P MIN ---  MAX --- W");
        }
        display.setCursor(5, 50);
        if (analyzerIntegratedSeconds > 0) {
            display.printf("AVG P %.3g W  PEAK I %.3g A",
                           averagePower, analyzerPeakCurrent);
        } else {
            display.printf("AVG P --- W  PEAK I %.3g A",
                           analyzerHasData ? analyzerPeakCurrent : 0);
        }
        display.setCursor(5, 61);
        if (analyzerStandbySeconds > 0) {
            display.printf("STANDBY P %.3g W", standbyPower);
        } else {
            display.print("STANDBY P --- W");
        }
        display.setCursor(5, 72);
        display.printf("ENERGY %.4g Wh", analyzerEnergyWh);
        display.setCursor(5, 83);
        display.printf("ELAPSED %s", elapsed);
        display.setCursor(5, 94);
        display.printf("RUN TIME %s", runtime);
        display.setCursor(5, 105);
        display.printf("DUTY %.1f%%  SAMPLES %lu", dutyPercent,
                       static_cast<unsigned long>(analyzerSampleCount));
    } else {
        display.setTextColor(LIGHTGREY);
        display.setCursor(5, 30);
        display.print("VOLTAGE BEFORE");
        display.setCursor(150, 30);
        if (analyzerHasStartup && analyzerStartupVoltageValid) {
            display.printf("%.4g V", analyzerStartupVoltageBefore);
        } else {
            display.print("---");
        }
        display.setCursor(5, 42);
        display.print("STARTUP PEAK CURRENT");
        display.setCursor(150, 42);
        if (analyzerHasStartup) {
            display.printf("%.4g A", analyzerStartupPeakCurrent);
        } else {
            display.print("---");
        }
        display.setCursor(5, 54);
        display.print("STARTUP MAX POWER");
        display.setCursor(150, 54);
        if (analyzerHasStartup) {
            display.printf("%.4g W", analyzerStartupPeakPower);
        } else {
            display.print("---");
        }
        display.setCursor(5, 66);
        display.print("MIN VOLTAGE");
        display.setCursor(150, 66);
        if (analyzerHasStartup) {
            display.printf("%.4g V", analyzerStartupMinimumVoltage);
        } else {
            display.print("---");
        }
        display.setCursor(5, 78);
        display.print("VOLTAGE SAG");
        display.setCursor(150, 78);
        if (analyzerHasStartup && analyzerStartupVoltageValid) {
            display.printf("%.4g V", analyzerStartupVoltageBefore -
                                         analyzerStartupMinimumVoltage);
        } else {
            display.print("---");
        }
        display.setCursor(5, 90);
        display.print("TIME TO STABLE");
        display.setCursor(150, 90);
        if (analyzerStartupActive) {
            display.print("CAPTURING");
        } else if (analyzerStartupStable) {
            display.printf("%.2f s", analyzerStartupSettlingMs / 1000.0);
        } else if (analyzerStartupTimedOut) {
            display.print("NOT STABLE");
        } else {
            display.print("---");
        }
        display.setCursor(5, 102);
        display.printf("START EVENTS %lu",
                       static_cast<unsigned long>(analyzerStartupCount));
    }

    display.setTextColor(DARKGREY);
    display.setCursor(5, 116);
    display.print(analyzerRunning ? "STOP TO CHANGE THRESHOLD"
                                  : "UP/DOWN PAGE  LEFT/RIGHT THRESHOLD");
    display.setCursor(5, 126);
    display.print("ENTER START/STOP  R RESET  BACK HOME");
}

void setAnalyzerIdleThreshold(int direction) {
    int index = static_cast<int>(analyzerIdleThresholdIndex) + direction;
    const int count = static_cast<int>(
        sizeof(kAnalyzerIdleThresholdsA) / sizeof(kAnalyzerIdleThresholdsA[0]));
    if (index < 0) {
        index = 0;
    } else if (index >= count) {
        index = count - 1;
    }
    if (static_cast<size_t>(index) == analyzerIdleThresholdIndex) {
        return;
    }
    analyzerIdleThresholdIndex = static_cast<size_t>(index);
    analyzerIdleThresholdA = kAnalyzerIdleThresholdsA[analyzerIdleThresholdIndex];
    resetLoadAnalyzerSession();
}

void saveCalibrationChanges(const char* message) {
    resetGraphHistory();
    batteryHasPreviousSample = false;
    batteryCurrentHistoryCount = 0;
    batteryCurrentHistoryNext = 0;
    batteryAverageCurrent = 0;
    updateAlertState();
    snprintf(calibrationMessage, sizeof(calibrationMessage), "%s",
             persistCalibrationSettings() ? message : "NVS SAVE ERROR");
}

void drawCalibrationScreen() {
    auto& display = M5Cardputer.Display;
    display.fillScreen(BLACK);
    display.setTextSize(1);
    display.setTextColor(CYAN);
    display.setCursor(5, 3);
    display.print("CALIBRATION");
    display.drawFastHLine(5, 14, display.width() - 10, DARKGREY);

    uint64_t raw = 0;
    double liveVoltage = 0;
    double liveCurrent = 0;
    bool voltageValid = moduleFound && findRegister(0x05, raw);
    if (voltageValid) {
        liveVoltage =
            calibrateVoltage(static_cast<double>(raw >> 4) * 195.3125e-6);
    }
    uint64_t config = 0;
    uint64_t shuntCal = 0;
    const bool currentScaleValid =
        findRegister(0x00, config) && findRegister(0x02, shuntCal) &&
        shuntCal > 0;
    const double currentLsb =
        currentScaleValid
            ? static_cast<double>(shuntCal) /
                  (kInaCalibrationFactor * shuntResistanceOhms() *
                   (((config >> 4) & 1) ? 4.0 : 1.0))
            : 0;
    bool currentValid = false;
    if (currentLsb > 0 && findRegister(0x07, raw)) {
        liveCurrent = calibrateCurrent(
            static_cast<double>(signExtend(raw >> 4, 20)) * currentLsb);
        currentValid = true;
    } else if (findRegister(0x04, raw)) {
        const double shuntLsbUv = ((config >> 4) & 1) ? 0.078125 : 0.3125;
        liveCurrent = calibrateCurrent(
            static_cast<double>(signExtend(raw >> 4, 20)) * shuntLsbUv *
            1.0e-6 / shuntResistanceOhms());
        currentValid = true;
    }
    display.setTextColor(LIGHTGREY);
    display.setCursor(5, 17);
    if (voltageValid && currentValid) {
        display.printf("LIVE V %.4g V  I %+.4g A", liveVoltage, liveCurrent);
    } else {
        display.print(moduleFound ? "LIVE V --  I --" : "INA228 NOT FOUND");
    }

    char values[6][24] = {};
    snprintf(values[0], sizeof(values[0]), "%.3f mOhm",
             calibrationProfile.shuntResistanceMilliOhm);
    snprintf(values[1], sizeof(values[1]), "%.4fx",
             calibrationProfile.voltageGain);
    snprintf(values[2], sizeof(values[2]), "%.4fx",
             calibrationProfile.currentGain);
    snprintf(values[3], sizeof(values[3]), "%+.2f mA",
             calibrationProfile.currentOffsetA * 1000.0);
    snprintf(values[4], sizeof(values[4]), "RUN");
    snprintf(values[5], sizeof(values[5]), "RESTORE");
    if (calibrationEditing) {
        snprintf(values[calibrationSelection], sizeof(values[0]), "%s",
                 calibrationEditBuffer);
    }

    static const char* const labels[6] = {
        "SHUNT R", "VOLTAGE GAIN", "CURRENT GAIN", "CURRENT ZERO",
        "AUTO ZERO", "FACTORY RESET"};
    for (size_t i = 0; i < 6; ++i) {
        const int y = 29 + static_cast<int>(i) * 12;
        if (i == calibrationSelection) {
            display.fillRect(4, y - 1, display.width() - 8, 11,
                             display.color565(0, 35, 65));
        }
        display.setTextColor(i == calibrationSelection ? CYAN : LIGHTGREY);
        display.setCursor(7, y);
        display.printf("%-14s", labels[i]);
        display.setCursor(105, y);
        display.print(values[i]);
    }

    display.setTextColor(calibrationStorageError ? RED : YELLOW);
    display.setCursor(5, 100);
    if (calibrationMessage[0]) {
        display.print(calibrationMessage);
    } else if (calibrationStorageError) {
        display.print("CALIBRATION STORAGE ERROR");
    } else {
        display.print("Edits save to NVS immediately");
    }
    display.setTextColor(DARKGREY);
    display.setCursor(5, 109);
    display.print("AUTO ZERO ONLY WITH LOAD DISCONNECTED");
    display.setCursor(5, 117);
    display.print(calibrationEditing ? "TYPE VALUE  ENTER APPLY"
                                     : "UP/DOWN SELECT  ENTER EDIT/ACTION");
    display.setCursor(5, 127);
    display.print("BACK HOME");
}

void beginCalibrationEdit() {
    double value = 0;
    switch (calibrationSelection) {
        case 0:
            value = calibrationProfile.shuntResistanceMilliOhm;
            break;
        case 1:
            value = calibrationProfile.voltageGain;
            break;
        case 2:
            value = calibrationProfile.currentGain;
            break;
        case 3:
            value = calibrationProfile.currentOffsetA * 1000.0;
            break;
        default:
            return;
    }
    snprintf(calibrationEditBuffer, sizeof(calibrationEditBuffer), "%.5g", value);
    calibrationEditLength = strlen(calibrationEditBuffer);
    calibrationEditing = true;
    calibrationMessage[0] = '\0';
}

void handleCalibrationKeys() {
    auto& keyboard = M5Cardputer.Keyboard;
    const auto& keys = keyboard.keysState();
    if (calibrationEditing) {
        if (keys.enter) {
            char* end = nullptr;
            const double value = strtod(calibrationEditBuffer, &end);
            bool valid = end != calibrationEditBuffer && *end == '\0';
            if (valid && calibrationSelection == 0 && value >= 0.1 &&
                value <= 100.0) {
                calibrationProfile.shuntResistanceMilliOhm =
                    static_cast<float>(value);
            } else if (valid && calibrationSelection == 1 && value >= 0.5 &&
                       value <= 1.5) {
                calibrationProfile.voltageGain = static_cast<float>(value);
            } else if (valid && calibrationSelection == 2 && value >= 0.5 &&
                       value <= 1.5) {
                calibrationProfile.currentGain = static_cast<float>(value);
            } else if (valid && calibrationSelection == 3 && value >= -1000 &&
                       value <= 1000) {
                calibrationProfile.currentOffsetA =
                    static_cast<float>(value / 1000.0);
            } else {
                valid = false;
                snprintf(calibrationMessage, sizeof(calibrationMessage),
                         "VALUE OUT OF RANGE");
            }
            if (valid) {
                calibrationEditing = false;
                saveCalibrationChanges("CALIBRATION SAVED");
            }
        } else if (keys.del) {
            if (calibrationEditLength > 0) {
                calibrationEditBuffer[--calibrationEditLength] = '\0';
            } else {
                calibrationEditing = false;
            }
        } else {
            for (char input : keys.word) {
                const bool decimalPoint =
                    input == '.' &&
                    strchr(calibrationEditBuffer, '.') == nullptr;
                const bool minusSign =
                    input == '-' && calibrationEditLength == 0;
                if (((input >= '0' && input <= '9') || decimalPoint ||
                     minusSign) &&
                    calibrationEditLength + 1 <
                        sizeof(calibrationEditBuffer)) {
                    calibrationEditBuffer[calibrationEditLength++] = input;
                    calibrationEditBuffer[calibrationEditLength] = '\0';
                }
            }
        }
        drawCalibrationScreen();
        return;
    }

    if (keys.del) {
        returnToDashboard();
    } else if (keyboard.isKeyPressed(';')) {
        if (calibrationSelection > 0) {
            --calibrationSelection;
        }
        drawCalibrationScreen();
    } else if (keyboard.isKeyPressed('.')) {
        if (calibrationSelection < 5) {
            ++calibrationSelection;
        }
        drawCalibrationScreen();
    } else if (keys.enter && calibrationSelection < 4) {
        beginCalibrationEdit();
        drawCalibrationScreen();
    } else if (keys.enter && calibrationSelection == 4) {
        uint64_t config = 0;
        double currentLsb = 0;
        double measuredCurrent = 0;
        if (!moduleFound ||
            !readGraphCalibration(config, currentLsb) ||
            !readGraphCurrent(config, currentLsb, measuredCurrent)) {
            snprintf(calibrationMessage, sizeof(calibrationMessage),
                     "INA228 READ ERROR");
        } else if (fabs((measuredCurrent -
                         calibrationProfile.currentOffsetA) /
                        calibrationProfile.currentGain) > 0.1) {
            snprintf(calibrationMessage, sizeof(calibrationMessage),
                     "CURRENT ABOVE 0.1 A");
        } else {
            const double rawCurrent =
                (measuredCurrent - calibrationProfile.currentOffsetA) /
                calibrationProfile.currentGain;
            calibrationProfile.currentOffsetA =
                static_cast<float>(-rawCurrent *
                                   calibrationProfile.currentGain);
            saveCalibrationChanges("CURRENT ZEROED");
        }
        drawCalibrationScreen();
    } else if (keys.enter && calibrationSelection == 5) {
        calibrationProfile = {2.0f, 1.0f, 1.0f, 0.0f};
        saveCalibrationChanges("FACTORY VALUES RESTORED");
        drawCalibrationScreen();
    }
}

void applyDisplayBrightness() {
    const uint8_t brightness = static_cast<uint8_t>(
        (255U * deviceSettings.brightnessPercent) / 100U);
    M5Cardputer.Display.setBrightness(brightness);
}

void drawSettingsScreen() {
    auto& display = M5Cardputer.Display;
    display.fillScreen(BLACK);
    display.setTextSize(1);
    display.setTextColor(CYAN);
    display.setCursor(5, 3);
    display.print("SETTINGS");
    display.drawFastHLine(5, 14, display.width() - 10, DARKGREY);

    char values[8][20] = {};
    snprintf(values[0], sizeof(values[0]), "%.2f s",
             deviceSettings.refreshIntervalMs / 1000.0);
    snprintf(values[1], sizeof(values[1]), "%s",
             deviceSettings.fahrenheit ? "Fahrenheit" : "Celsius");
    snprintf(values[2], sizeof(values[2]), "%u%%",
             deviceSettings.brightnessPercent);
    snprintf(values[3], sizeof(values[3]), "%s",
             deviceSettings.soundEnabled ? "ON" : "OFF");
    snprintf(values[4], sizeof(values[4]), "%.3g V%s",
             deviceSettings.lowVoltageLimitV,
             deviceSettings.lowVoltageLimitV == 0 ? " OFF" : "");
    snprintf(values[5], sizeof(values[5]), "%.3g V%s",
             deviceSettings.highVoltageLimitV,
             deviceSettings.highVoltageLimitV == 0 ? " OFF" : "");
    snprintf(values[6], sizeof(values[6]), "%.3g A%s",
             deviceSettings.highCurrentLimitA,
             deviceSettings.highCurrentLimitA == 0 ? " OFF" : "");
    snprintf(values[7], sizeof(values[7]), "%.3g W%s",
             deviceSettings.highPowerLimitW,
             deviceSettings.highPowerLimitW == 0 ? " OFF" : "");
    if (settingsEditing) {
        snprintf(values[settingsSelection], sizeof(values[0]), "%s",
                 settingsEditBuffer);
    }

    static const char* const labels[8] = {
        "REFRESH", "TEMP UNIT", "BRIGHTNESS", "ALERT SOUND",
        "LOW VOLT", "HIGH VOLT", "HIGH CURRENT", "HIGH POWER"};
    const size_t first = settingsSelection >= 6 ? settingsSelection - 5 : 0;
    for (size_t row = 0; row < 7; ++row) {
        const size_t index = first + row;
        if (index >= 8) {
            break;
        }
        const int y = 20 + static_cast<int>(row) * 12;
        if (index == settingsSelection) {
            display.fillRect(4, y - 1, display.width() - 8, 11,
                             display.color565(0, 35, 65));
        }
        display.setTextColor(index == settingsSelection ? CYAN : LIGHTGREY);
        display.setCursor(7, y);
        display.printf("%-14s", labels[index]);
        display.setCursor(105, y);
        display.print(values[index]);
    }

    display.setTextColor(settingsStorageError ? RED : YELLOW);
    display.setCursor(5, 103);
    if (settingsMessage[0]) {
        display.print(settingsMessage);
    } else if (settingsStorageError) {
        display.print("SETTINGS STORAGE ERROR");
    } else {
        display.print("0 THRESHOLD DISABLES ALERT");
    }
    display.setTextColor(DARKGREY);
    display.setCursor(5, 116);
    display.print(settingsEditing ? "TYPE VALUE  ENTER APPLY"
                                  : "UP/DOWN SELECT  LEFT/RIGHT CHANGE");
    display.setCursor(5, 126);
    display.print("BACK HOME");
}

void saveSettingsChanges(const char* message) {
    activeAlertFlags = 0;
    previousAlertFlags = 0;
    alertStateInitialized = false;
    applyDisplayBrightness();
    updateAlertState();
    snprintf(settingsMessage, sizeof(settingsMessage), "%s",
             persistDeviceSettings() ? message : "NVS SAVE ERROR");
}

void beginSettingsEdit() {
    float value = 0;
    switch (settingsSelection) {
        case 4:
            value = deviceSettings.lowVoltageLimitV;
            break;
        case 5:
            value = deviceSettings.highVoltageLimitV;
            break;
        case 6:
            value = deviceSettings.highCurrentLimitA;
            break;
        case 7:
            value = deviceSettings.highPowerLimitW;
            break;
        default:
            return;
    }
    snprintf(settingsEditBuffer, sizeof(settingsEditBuffer), "%.5g", value);
    settingsEditLength = strlen(settingsEditBuffer);
    settingsEditing = true;
    settingsMessage[0] = '\0';
}

void handleSettingsKeys() {
    auto& keyboard = M5Cardputer.Keyboard;
    const auto& keys = keyboard.keysState();
    if (settingsEditing) {
        if (keys.enter) {
            char* end = nullptr;
            const double value = strtod(settingsEditBuffer, &end);
            bool valid = end != settingsEditBuffer && *end == '\0';
            const double maximum = settingsSelection == 4 || settingsSelection == 5
                                       ? 85.0
                                       : (settingsSelection == 6 ? 20.48 : 1740.8);
            if (!valid || value < 0 || value > maximum) {
                valid = false;
                snprintf(settingsMessage, sizeof(settingsMessage),
                         "VALUE OUT OF RANGE");
            } else if (settingsSelection == 4 &&
                       value > 0 && deviceSettings.highVoltageLimitV > 0 &&
                       value >= deviceSettings.highVoltageLimitV) {
                valid = false;
                snprintf(settingsMessage, sizeof(settingsMessage),
                         "LOW MUST BE BELOW HIGH");
            } else if (settingsSelection == 5 &&
                       value > 0 && deviceSettings.lowVoltageLimitV > 0 &&
                       value <= deviceSettings.lowVoltageLimitV) {
                valid = false;
                snprintf(settingsMessage, sizeof(settingsMessage),
                         "HIGH MUST EXCEED LOW");
            }
            if (valid) {
                switch (settingsSelection) {
                    case 4:
                        deviceSettings.lowVoltageLimitV = value;
                        break;
                    case 5:
                        deviceSettings.highVoltageLimitV = value;
                        break;
                    case 6:
                        deviceSettings.highCurrentLimitA = value;
                        break;
                    case 7:
                        deviceSettings.highPowerLimitW = value;
                        break;
                }
                settingsEditing = false;
                saveSettingsChanges("SETTINGS SAVED");
            }
        } else if (keys.del) {
            if (settingsEditLength > 0) {
                settingsEditBuffer[--settingsEditLength] = '\0';
            } else {
                settingsEditing = false;
            }
        } else {
            for (char input : keys.word) {
                const bool decimalPoint =
                    input == '.' && strchr(settingsEditBuffer, '.') == nullptr;
                if (((input >= '0' && input <= '9') || decimalPoint) &&
                    settingsEditLength + 1 < sizeof(settingsEditBuffer)) {
                    settingsEditBuffer[settingsEditLength++] = input;
                    settingsEditBuffer[settingsEditLength] = '\0';
                }
            }
        }
        drawSettingsScreen();
        return;
    }

    if (keys.del) {
        returnToDashboard();
    } else if (keyboard.isKeyPressed(';')) {
        if (settingsSelection > 0) {
            --settingsSelection;
        }
        drawSettingsScreen();
    } else if (keyboard.isKeyPressed('.')) {
        if (settingsSelection < 7) {
            ++settingsSelection;
        }
        drawSettingsScreen();
    } else if (keys.enter && settingsSelection >= 4) {
        beginSettingsEdit();
        drawSettingsScreen();
    } else if (keyboard.isKeyPressed(',') ||
               keyboard.isKeyPressed('/')) {
        const int direction = keyboard.isKeyPressed(',') ? -1 : 1;
        if (settingsSelection == 0) {
            size_t index = 0;
            while (index + 1 < kRefreshIntervalCount &&
                   kRefreshIntervalsMs[index] != deviceSettings.refreshIntervalMs) {
                ++index;
            }
            const int nextIndex = max(
                0, min(static_cast<int>(kRefreshIntervalCount) - 1,
                       static_cast<int>(index) + direction));
            deviceSettings.refreshIntervalMs =
                kRefreshIntervalsMs[static_cast<size_t>(nextIndex)];
        } else if (settingsSelection == 1) {
            deviceSettings.fahrenheit = !deviceSettings.fahrenheit;
            resetGraphHistory();
        } else if (settingsSelection == 2) {
            deviceSettings.brightnessPercent = static_cast<uint8_t>(
                max(10, min(100,
                            static_cast<int>(deviceSettings.brightnessPercent) +
                                direction * 10)));
        } else if (settingsSelection == 3) {
            deviceSettings.soundEnabled = !deviceSettings.soundEnabled;
        }
        if (settingsSelection < 4) {
            saveSettingsChanges("SETTINGS SAVED");
        }
        drawSettingsScreen();
    } else if (keys.enter && settingsSelection < 4) {
        if (settingsSelection == 1) {
            deviceSettings.fahrenheit = !deviceSettings.fahrenheit;
            resetGraphHistory();
        } else if (settingsSelection == 3) {
            deviceSettings.soundEnabled = !deviceSettings.soundEnabled;
        } else {
            return;
        }
        saveSettingsChanges("SETTINGS SAVED");
        drawSettingsScreen();
    }
}

const char* statusText() {
    switch (diagnosticStatus) {
        case DiagnosticStatus::BusUnavailable:
            return "Grove I2C bus unavailable";
        case DiagnosticStatus::NoDevice:
            return "No device at 0x40-0x4F";
        case DiagnosticStatus::UnsupportedDevice:
            return "I2C ACK, not verified INA228";
        case DiagnosticStatus::ReadError:
            return "INA228 register read error";
        case DiagnosticStatus::Ready:
            return "INA228 detected";
        case DiagnosticStatus::NotScanned:
        default:
            return "Scanning Grove I2C...";
    }
}

void drawDiagnosticHeader() {
    auto& display = M5Cardputer.Display;
    display.fillScreen(BLACK);
    display.setTextSize(1);
    display.setTextColor(WHITE);
    display.setCursor(8, 5);
    display.print("INA228 MODULE TEST");
    display.setCursor(display.width() - 44, 5);
    display.printf("%u/%u", static_cast<unsigned>(diagnosticPage + 1),
                   static_cast<unsigned>(kDiagnosticPageCount));
    display.drawFastHLine(8, 18, display.width() - 16, DARKGREY);
}

void drawDiagnosticError() {
    auto& display = M5Cardputer.Display;
    drawDiagnosticHeader();
    display.setTextColor(YELLOW);
    display.setCursor(8, 30);
    display.print(statusText());

    if (diagnosticStatus == DiagnosticStatus::UnsupportedDevice) {
        display.setTextColor(LIGHTGREY);
        display.setCursor(8, 48);
        display.printf("Address: 0x%02X", moduleAddress);
        display.setCursor(8, 62);
        display.printf("MFG ID: 0x%04X", moduleManufacturerId);
        display.setCursor(8, 76);
        display.printf("Device ID: 0x%03X", moduleDeviceId);
    } else {
        display.setTextColor(LIGHTGREY);
        display.setCursor(8, 49);
        display.print("SDA=G1 SCL=G2; check module power.");
    }
}

void drawSummaryPage() {
    auto& display = M5Cardputer.Display;
    uint64_t config = 0;
    uint64_t adcConfig = 0;
    uint64_t shuntCal = 0;
    uint64_t raw = 0;
    findRegister(0x00, config);
    findRegister(0x01, adcConfig);
    findRegister(0x02, shuntCal);
    drawDiagnosticHeader();
    display.setTextColor(LIGHTGREY);

    if (diagnosticPage == 0) {
        uint64_t value = 0;
        display.setCursor(8, 23);
        display.printf("ADDR 0x%02X  MFG 0x%04X", moduleAddress,
                       moduleManufacturerId);
        display.setCursor(8, 35);
        display.printf("DEVICE 0x%03X", moduleDeviceId);

        if (findRegister(0x05, value)) {
            display.setCursor(8, 47);
            display.printf("BUS     %8.4f V", static_cast<double>(value >> 4) *
                                                   195.3125e-6);
        } else {
            display.setCursor(8, 47);
            display.print("BUS     read error");
        }

        if (findRegister(0x04, value)) {
            const int64_t shuntCounts = signExtend(value >> 4, 20);
            const double lsbUv = ((config >> 4) & 1) ? 0.078125 : 0.3125;
            display.setCursor(8, 59);
            display.printf("SHUNT  %+9.2f uV",
                           static_cast<double>(shuntCounts) * lsbUv);
        } else {
            display.setCursor(8, 59);
            display.print("SHUNT   read error");
        }

        if (findRegister(0x06, value)) {
            display.setCursor(8, 71);
            display.printf("DIE TEMP %7.2f C",
                           static_cast<double>(signExtend(value, 16)) * 0.0078125);
        } else {
            display.setCursor(8, 71);
            display.print("DIE TEMP read error");
        }

        const double currentLsb = shuntCal == 0
                                      ? 0
                                      : static_cast<double>(shuntCal) /
                                            (kInaCalibrationFactor *
                                             shuntResistanceOhms() *
                                             (((config >> 4) & 1) ? 4.0 : 1.0));
        if (currentLsb > 0 && findRegister(0x07, value)) {
            display.setCursor(8, 83);
            display.printf("CURRENT %+8.4f A",
                           static_cast<double>(signExtend(value >> 4, 20)) *
                               currentLsb);
        } else {
            display.setCursor(8, 83);
            display.print("CURRENT raw; SHUNT_CAL=0");
        }

        if (currentLsb > 0 && findRegister(0x08, value)) {
            display.setCursor(8, 95);
            display.printf("POWER   %8.4f W",
                           static_cast<double>(value) * 3.2 * currentLsb);
        } else {
            display.setCursor(8, 95);
            display.print("POWER   raw; uncalibrated");
        }
    } else {
        const double currentLsb = shuntCal == 0
                                      ? 0
                                      : static_cast<double>(shuntCal) /
                                            (kInaCalibrationFactor *
                                             shuntResistanceOhms() *
                                             (((config >> 4) & 1) ? 4.0 : 1.0));
        display.setCursor(8, 25);
        display.printf("SHUNT_CAL 0x%04llX  R=%.2fmOhm",
                       static_cast<unsigned long long>(shuntCal),
                       calibrationProfile.shuntResistanceMilliOhm);
        display.setCursor(8, 37);
        if (currentLsb > 0) {
            display.printf("CURRENT_LSB %.6f A/LSB", currentLsb);
        } else {
            display.print("Current scale unavailable");
        }
        display.setCursor(8, 49);
        display.printf("CONFIG     0x%04llX",
                       static_cast<unsigned long long>(config));
        display.setCursor(8, 61);
        display.printf("ADC_CONFIG 0x%04llX",
                       static_cast<unsigned long long>(adcConfig));

        if (currentLsb > 0 && findRegister(0x09, raw)) {
            const double energyJ = static_cast<double>(raw) * 16.0 * 3.2 *
                                   currentLsb;
            display.setCursor(8, 73);
            display.printf("ENERGY %8.4f J / %.4f Wh", energyJ,
                           energyJ / 3600.0);
        } else {
            display.setCursor(8, 73);
            display.print("ENERGY raw; uncalibrated");
        }

        if (currentLsb > 0 && findRegister(0x0A, raw)) {
            const double chargeC =
                static_cast<double>(signExtend(raw, 40)) * currentLsb;
            display.setCursor(8, 85);
            display.printf("CHARGE %+8.4f C / %.4f Ah", chargeC,
                           chargeC / 3600.0);
        } else {
            display.setCursor(8, 85);
            display.print("CHARGE raw; uncalibrated");
        }

        display.setCursor(8, 97);
        if (findRegister(0x0B, raw)) {
            display.printf("DIAG_ALRT 0x%04llX",
                           static_cast<unsigned long long>(raw));
        } else {
            display.print("DIAG_ALRT not read (D clears flags)");
        }
    }
}

void drawRawRegisterPage() {
    auto& display = M5Cardputer.Display;
    drawDiagnosticHeader();
    const size_t rawPage = diagnosticPage - kSummaryPageCount;
    const size_t firstRegister = rawPage * kRegistersPerPage;
    display.setTextColor(LIGHTGREY);

    for (size_t row = 0; row < kRegistersPerPage; ++row) {
        const size_t index = firstRegister + row;
        if (index >= kRegisterCount) {
            break;
        }

        display.setCursor(8, 29 + static_cast<int>(row) * 14);
        if (registerValid[index]) {
            display.printf("0x%02X %-12s 0x%0*llX",
                           kInaRegisters[index].address, kInaRegisters[index].name,
                           static_cast<int>(kInaRegisters[index].size * 2),
                           static_cast<unsigned long long>(registerValues[index]));
        } else if (kInaRegisters[index].address == 0x0B) {
            display.printf("0x%02X %-12s PRESS D TO READ",
                           kInaRegisters[index].address, kInaRegisters[index].name);
        } else {
            display.printf("0x%02X %-12s READ ERROR", kInaRegisters[index].address,
                           kInaRegisters[index].name);
        }
    }
}

void drawDiagnosticScreen() {
    if (!moduleFound) {
        drawDiagnosticError();
    } else if (diagnosticPage < kSummaryPageCount) {
        drawSummaryPage();
    } else {
        drawRawRegisterPage();
    }

    auto& display = M5Cardputer.Display;
    display.setTextColor(DARKGREY);
    display.setCursor(8, display.height() - 10);
    display.print("UP/DOWN PAGE  R SCAN  D ALERTS  BACK");
}

void moveSelection(int direction) {
    if (direction < 0) {
        selectedPage = selectedPage == 0 ? kPageCount - 1 : selectedPage - 1;
    } else {
        selectedPage = (selectedPage + 1) % kPageCount;
    }
    drawDashboard();
}

void returnToDashboard() {
    currentScreen = UiScreen::Dashboard;
    selectedPage = 0;
    drawDashboard();
}

void openSelectedPage() {
    if (kPages[selectedPage].diagnostic) {
        currentScreen = UiScreen::Diagnostic;
        diagnosticPage = 0;
        scanIna228();
        drawDiagnosticScreen();
    } else if (selectedPage == 0) {
        currentScreen = UiScreen::Dashboard;
        drawDashboard();
    } else if (selectedPage == kBatteryPageIndex) {
        currentScreen = UiScreen::Battery;
        drawBatteryScreen();
    } else if (selectedPage == kMinMaxPageIndex) {
        currentScreen = UiScreen::MinMax;
        beginMinMaxSession();
        drawMinMaxScreen();
    } else if (selectedPage == kAnalyzerPageIndex) {
        currentScreen = UiScreen::Analyzer;
        analyzerPage = 0;
        resetLoadAnalyzerSession();
        drawAnalyzerScreen();
    } else if (selectedPage == kCalibrationPageIndex) {
        currentScreen = UiScreen::Calibration;
        calibrationSelection = 0;
        calibrationEditing = false;
        calibrationMessage[0] = '\0';
        drawCalibrationScreen();
    } else if (selectedPage == kSettingsPageIndex) {
        currentScreen = UiScreen::Settings;
        settingsSelection = 0;
        settingsEditing = false;
        settingsMessage[0] = '\0';
        drawSettingsScreen();
    } else if (selectedPage == kGraphPageIndex) {
        currentScreen = UiScreen::Graph;
        graphSettingsOpen = false;
        resetGraphHistory();
        drawGraphScreen();
    } else {
        currentScreen = UiScreen::Feature;
        drawSelectedPage();
    }
}

void moveDiagnosticPage(int direction) {
    if (direction < 0 && diagnosticPage > 0) {
        --diagnosticPage;
    } else if (direction > 0 && diagnosticPage + 1 < kDiagnosticPageCount) {
        ++diagnosticPage;
    } else {
        return;
    }
    drawDiagnosticScreen();
}

}  // namespace

void setup() {
    auto config = M5.config();
    config.fallback_board = m5::board_t::board_M5CardputerADV;
    M5Cardputer.begin(config, true);
    M5Cardputer.Ex_I2C.setPort(I2C_NUM_0, kGroveSdaGpio, kGroveSclGpio);
    M5Cardputer.Display.setRotation(kLandscapeRotation);
    if (M5Cardputer.Display.width() < M5Cardputer.Display.height()) {
        M5Cardputer.Display.setRotation(1);
    }
    loadCalibrationSettings();
    loadDeviceSettings();
    applyDisplayBrightness();
    loadBatteryStorage();
    loadGraphSettings();
    scanIna228();
    drawDashboard();
}

void loop() {
    M5Cardputer.update();

    if ((currentScreen == UiScreen::MinMax ||
         currentScreen == UiScreen::MinMaxFilename) &&
        (minMaxLastSampleAt == 0 ||
         millis() - minMaxLastSampleAt >= kMinMaxSampleIntervalMs)) {
        sampleMinMax();
        if (currentScreen == UiScreen::MinMax) {
            drawMinMaxScreen();
        }
    }

    if (currentScreen == UiScreen::Analyzer && analyzerRunning &&
        (analyzerLastSampleAt == 0 ||
         millis() - analyzerLastSampleAt >= kAnalyzerSampleIntervalMs)) {
        sampleLoadAnalyzer();
        drawAnalyzerScreen();
    }

    if ((currentScreen == UiScreen::Battery ||
         currentScreen == UiScreen::BatteryHistory) &&
        moduleFound &&
        (batteryLastSampleAt == 0 ||
         millis() - batteryLastSampleAt >= kBatterySampleIntervalMs)) {
        const bool testWasActive = batteryTestActive;
        sampleBattery();
        if (currentScreen == UiScreen::Battery) {
            drawBatteryScreen();
        } else if (testWasActive && !batteryTestActive) {
            drawBatteryHistory();
        }
        if (millis() - batteryLastSaveAt >= kBatterySaveIntervalMs) {
            writeBatteryStorage(false);
        }
    }

    if (currentScreen == UiScreen::Graph && !graphSettingsOpen && moduleFound &&
        (graphLastSampleAt == 0 ||
         millis() - graphLastSampleAt >=
             kGraphRefreshIntervalsMs[graphRefreshIndex])) {
        sampleGraph();
        const uint32_t sampleInterval =
            kGraphRefreshIntervalsMs[graphRefreshIndex];
        const uint32_t displayInterval =
            sampleInterval > kGraphMinDisplayRefreshMs
                ? sampleInterval
                : kGraphMinDisplayRefreshMs;
        if (graphLastDrawAt == 0 ||
            millis() - graphLastDrawAt >= displayInterval) {
            drawGraphScreen();
        }
    }

    if (moduleFound &&
        millis() - lastDiagnosticRefresh >= deviceSettings.refreshIntervalMs) {
        readAllRegisters();
        if (currentScreen == UiScreen::Dashboard) {
            drawDashboard();
        } else if (currentScreen == UiScreen::Diagnostic) {
            drawDiagnosticScreen();
        } else if (currentScreen == UiScreen::Calibration) {
            drawCalibrationScreen();
        }
    }

    if (!M5Cardputer.Keyboard.isChange()) {
        return;
    }

    const auto& keys = M5Cardputer.Keyboard.keysState();

    if (currentScreen == UiScreen::Dashboard) {
        if (M5Cardputer.Keyboard.isKeyPressed(',')) {
            moveSelection(-1);
        } else if (M5Cardputer.Keyboard.isKeyPressed('/')) {
            moveSelection(1);
        } else if (keys.enter) {
            openSelectedPage();
        } else if (keys.del) {
            selectedPage = 0;
            drawDashboard();
        }
        return;
    }

    if (currentScreen == UiScreen::Battery) {
        if (keys.del) {
            if (batteryTestActive) {
                batteryTestMessage = "STOP TEST FIRST";
                drawBatteryScreen();
            } else {
                writeBatteryStorage(false);
                returnToDashboard();
            }
        } else if (keys.enter) {
            if (batteryTestActive) {
                batteryTestMessage = "STOP TEST FIRST";
                drawBatteryScreen();
            } else {
                batteryProfileDraft = batteryProfile;
                batteryProfileSelection = 0;
                batteryProfileMessage = "";
                batteryProfileEditing = false;
                currentScreen = UiScreen::BatterySetup;
                drawBatteryProfile();
            }
        } else if (M5Cardputer.Keyboard.isKeyPressed('h')) {
            currentScreen = UiScreen::BatteryHistory;
            drawBatteryHistory();
        } else if (M5Cardputer.Keyboard.isKeyPressed('t')) {
            startBatteryTest();
            drawBatteryScreen();
        } else if (M5Cardputer.Keyboard.isKeyPressed('r')) {
            resetBatteryMeasurement();
            drawBatteryScreen();
        }
        return;
    }

    if (currentScreen == UiScreen::BatterySetup) {
        handleBatteryProfileKeys();
        return;
    }

    if (currentScreen == UiScreen::BatteryHistory) {
        if (keys.del) {
            currentScreen = UiScreen::Battery;
            drawBatteryScreen();
        }
        return;
    }

    if (currentScreen == UiScreen::MinMax) {
        if (keys.del) {
            returnToDashboard();
        } else if (M5Cardputer.Keyboard.isKeyPressed('f')) {
            minMaxFilenameLength = 0;
            minMaxFilename[0] = '\0';
            minMaxMessage[0] = '\0';
            currentScreen = UiScreen::MinMaxFilename;
            drawMinMaxFilename();
        } else if (M5Cardputer.Keyboard.isKeyPressed('r')) {
            resetMinMaxSession();
            snprintf(minMaxMessage, sizeof(minMaxMessage), "SESSION RESET");
            drawMinMaxScreen();
        }
        return;
    }

    if (currentScreen == UiScreen::MinMaxFilename) {
        if (keys.del) {
            if (minMaxFilenameLength > 0) {
                minMaxFilename[--minMaxFilenameLength] = '\0';
            } else {
                currentScreen = UiScreen::MinMax;
                drawMinMaxScreen();
                return;
            }
        } else if (keys.enter) {
            if (minMaxFilenameLength == 0) {
                snprintf(minMaxMessage, sizeof(minMaxMessage), "ENTER A FILE NAME");
            } else if (saveMinMaxCsv(minMaxFilename)) {
                currentScreen = UiScreen::MinMax;
                drawMinMaxScreen();
                return;
            }
        } else {
            for (char input : keys.word) {
                const bool validCharacter =
                    (input >= 'a' && input <= 'z') ||
                    (input >= 'A' && input <= 'Z') ||
                    (input >= '0' && input <= '9') || input == '_' ||
                    input == '-';
                if (validCharacter &&
                    minMaxFilenameLength + 1 < sizeof(minMaxFilename)) {
                    minMaxFilename[minMaxFilenameLength++] = input;
                    minMaxFilename[minMaxFilenameLength] = '\0';
                }
            }
        }
        drawMinMaxFilename();
        return;
    }

    if (currentScreen == UiScreen::Analyzer) {
        if (keys.del) {
            if (analyzerRunning) {
                analyzerSessionElapsedMs = millis() - analyzerSessionStartedAt;
                analyzerRunning = false;
            }
            returnToDashboard();
        } else if (keys.enter) {
            if (analyzerRunning) {
                analyzerSessionElapsedMs = millis() - analyzerSessionStartedAt;
                analyzerRunning = false;
                analyzerHasPreviousSample = false;
                analyzerStartupActive = false;
            } else if (moduleFound) {
                resetLoadAnalyzerSession();
                analyzerRunning = true;
                analyzerSessionStartedAt = millis();
            }
            drawAnalyzerScreen();
        } else if (M5Cardputer.Keyboard.isKeyPressed('r')) {
            resetLoadAnalyzerSession();
            drawAnalyzerScreen();
        } else if (M5Cardputer.Keyboard.isKeyPressed(';') ||
                   M5Cardputer.Keyboard.isKeyPressed('.')) {
            analyzerPage = analyzerPage == 0 ? 1 : 0;
            drawAnalyzerScreen();
        } else if (!analyzerRunning &&
                   (M5Cardputer.Keyboard.isKeyPressed(',') ||
                    M5Cardputer.Keyboard.isKeyPressed('/'))) {
            setAnalyzerIdleThreshold(
                M5Cardputer.Keyboard.isKeyPressed(',') ? -1 : 1);
            drawAnalyzerScreen();
        }
        return;
    }

    if (currentScreen == UiScreen::Calibration) {
        handleCalibrationKeys();
        return;
    }

    if (currentScreen == UiScreen::Settings) {
        handleSettingsKeys();
        return;
    }

    if (currentScreen == UiScreen::Graph) {
        if (keys.del) {
            if (graphSettingsOpen) {
                graphSettingsOpen = false;
                drawGraphScreen();
            } else {
                returnToDashboard();
            }
            return;
        }

        if (graphSettingsOpen) {
            if (M5Cardputer.Keyboard.isKeyPressed(';')) {
                if (graphSelectedSetting > 0) {
                    --graphSelectedSetting;
                }
                drawGraphSettings();
            } else if (M5Cardputer.Keyboard.isKeyPressed('.')) {
                if (graphSelectedSetting < 3) {
                    ++graphSelectedSetting;
                }
                drawGraphSettings();
            } else if (M5Cardputer.Keyboard.isKeyPressed(',')) {
                changeGraphSetting(-1);
                drawGraphSettings();
            } else if (M5Cardputer.Keyboard.isKeyPressed('/')) {
                changeGraphSetting(1);
                drawGraphSettings();
            } else if (keys.enter) {
                graphSettingsOpen = false;
                resetGraphHistory();
                drawGraphScreen();
            }
        } else if (keys.enter) {
            graphSettingsOpen = true;
            graphSelectedSetting = 0;
            drawGraphSettings();
        } else if (M5Cardputer.Keyboard.isKeyPressed(';') ||
                   M5Cardputer.Keyboard.isKeyPressed('.')) {
            int metric = static_cast<int>(graphMetric);
            metric += M5Cardputer.Keyboard.isKeyPressed(';') ? -1 : 1;
            if (metric < 0) {
                metric = static_cast<int>(kGraphMetricCount) - 1;
            } else if (metric >= static_cast<int>(kGraphMetricCount)) {
                metric = 0;
            }
            selectGraphMetric(static_cast<GraphMetric>(metric));
            drawGraphScreen();
        }
        return;
    }

    if (currentScreen == UiScreen::Feature) {
        if (keys.del) {
            returnToDashboard();
        }
        return;
    }

    if (keys.del) {
        returnToDashboard();
        return;
    }

    if (M5Cardputer.Keyboard.isKeyPressed(';')) {
        moveDiagnosticPage(-1);
    } else if (M5Cardputer.Keyboard.isKeyPressed('.')) {
        moveDiagnosticPage(1);
    } else if (M5Cardputer.Keyboard.isKeyPressed('r')) {
        scanIna228();
        drawDiagnosticScreen();
    } else if (M5Cardputer.Keyboard.isKeyPressed('d') && moduleFound) {
        uint64_t alerts = 0;
        bool readSucceeded = false;
        for (size_t i = 0; i < kRegisterCount; ++i) {
            if (kInaRegisters[i].address == 0x0B) {
                readSucceeded = readRegister(moduleAddress, 0x0B,
                                             kInaRegisters[i].size, alerts);
                registerValid[i] = readSucceeded;
                registerValues[i] = alerts;
                break;
            }
        }
        if (!readSucceeded) {
            diagnosticStatus = DiagnosticStatus::ReadError;
        }
        drawDiagnosticScreen();
    }
}

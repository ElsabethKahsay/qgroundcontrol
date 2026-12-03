// Phase 2 GCS failsafe, step 6: the pre-flight check of the aircraft settings
// that would stop the GCS flying the drone after RC loss (GcsControlParamCheck).

#include <QTest>

#include "UnitTest.h"
#include "GcsControlParamCheck.h"
#include "mocks/MockTelemetryBridge.h"

class GcsControlParamCheckTest : public UnitTest {
    Q_OBJECT

private slots:
    void testTheAircraftsOwnValuesPass();
    void testIgnoreOverridesWarns();
    void testOtherRcOptionBitsAreFine();
    void testWrongGcsSysIdWarns();
    void testGcsSysIdRange();
    void testOlderSysIdName();
    void testOverrideTimeLimits();
    void testNoRcFailsafeMeansNoDetection();
    void testNothingReported();
    void testNoTelemetry();

private:
    /// A check on a connected bridge, with the 22-inch copter's values.
    static void aircraft(GcsControlParamCheck &c)
    {
        c.setGcsSysIdProvider([]() { return 255; });
        c.setTestValue(QStringLiteral("param_RC_OPTIONS"), 14880.0);
        c.setTestValue(QStringLiteral("param_MAV_GCS_SYSID"), 255.0);
        c.setTestValue(QStringLiteral("param_MAV_GCS_SYSID_HI"), 0.0);
        c.setTestValue(QStringLiteral("param_RC_OVERRIDE_TIME"), 3.0);
    }
};

void GcsControlParamCheckTest::testTheAircraftsOwnValuesPass()
{
    MockTelemetryBridge bridge;
    bridge.setConnected(true);
    bridge.setConnectionQuality(100);
    GcsControlParamCheck c(&bridge);
    aircraft(c);
    c.evaluate();
    QCOMPARE(c.status(), CheckStatus::Passed);
    QVERIFY2(c.message().contains(QStringLiteral("255")), qPrintable(c.message()));
    QVERIFY(!c.mandatory());                        // a warning at most, until the airframe decides
}

void GcsControlParamCheckTest::testIgnoreOverridesWarns()
{
    MockTelemetryBridge bridge;
    bridge.setConnected(true);
    bridge.setConnectionQuality(100);
    GcsControlParamCheck c(&bridge);
    aircraft(c);
    c.setTestValue(QStringLiteral("param_RC_OPTIONS"), 14880.0 + 2);     // bit 1
    c.evaluate();
    QCOMPARE(c.status(), CheckStatus::Warning);
    QVERIFY2(c.message().contains(QStringLiteral("ignores GCS overrides")), qPrintable(c.message()));
}

void GcsControlParamCheckTest::testOtherRcOptionBitsAreFine()
{
    MockTelemetryBridge bridge;
    bridge.setConnected(true);
    bridge.setConnectionQuality(100);
    GcsControlParamCheck c(&bridge);
    aircraft(c);
    c.setTestValue(QStringLiteral("param_RC_OPTIONS"), 1.0 + 4 + 8 + 32);  // bits 0, 2, 3, 5: not this feature's
    c.evaluate();
    QCOMPARE(c.status(), CheckStatus::Passed);
}

void GcsControlParamCheckTest::testWrongGcsSysIdWarns()
{
    MockTelemetryBridge bridge;
    bridge.setConnected(true);
    bridge.setConnectionQuality(100);
    GcsControlParamCheck c(&bridge);
    aircraft(c);
    c.setTestValue(QStringLiteral("param_MAV_GCS_SYSID"), 250.0);
    c.evaluate();
    QCOMPARE(c.status(), CheckStatus::Warning);
    QVERIFY2(c.message().contains(QStringLiteral("MAV_GCS_SYSID = 250 but the GCS is 255")), qPrintable(c.message()));
}

void GcsControlParamCheckTest::testGcsSysIdRange()
{
    MockTelemetryBridge bridge;
    bridge.setConnected(true);
    bridge.setConnectionQuality(100);
    GcsControlParamCheck c(&bridge);
    aircraft(c);
    c.setTestValue(QStringLiteral("param_MAV_GCS_SYSID"), 250.0);
    c.setTestValue(QStringLiteral("param_MAV_GCS_SYSID_HI"), 255.0);     // 250-255 accepted
    c.evaluate();
    QCOMPARE(c.status(), CheckStatus::Passed);
    c.setGcsSysIdProvider([]() { return 249; });
    c.evaluate();
    QCOMPARE(c.status(), CheckStatus::Warning);
}

void GcsControlParamCheckTest::testOlderSysIdName()
{
    MockTelemetryBridge bridge;
    bridge.setConnected(true);
    bridge.setConnectionQuality(100);
    GcsControlParamCheck c(&bridge);
    c.setGcsSysIdProvider([]() { return 255; });
    c.setTestValue(QStringLiteral("param_SYSID_MYGCS"), 254.0);
    c.evaluate();
    QCOMPARE(c.status(), CheckStatus::Warning);
    QVERIFY(c.message().contains(QStringLiteral("SYSID_MYGCS = 254")));
}

void GcsControlParamCheckTest::testOverrideTimeLimits()
{
    MockTelemetryBridge bridge;
    bridge.setConnected(true);
    bridge.setConnectionQuality(100);
    GcsControlParamCheck c(&bridge);
    aircraft(c);
    c.setTestValue(QStringLiteral("param_RC_OVERRIDE_TIME"), 0.0);
    c.evaluate();
    QCOMPARE(c.status(), CheckStatus::Warning);
    QVERIFY(c.message().contains(QStringLiteral("turns the GCS controls off")));
    c.setTestValue(QStringLiteral("param_RC_OVERRIDE_TIME"), -1.0);
    c.evaluate();
    QCOMPARE(c.status(), CheckStatus::Warning);
    QVERIFY(c.message().contains(QStringLiteral("never times out")));
    QVERIFY(c.message().contains(QStringLiteral("returning remote")));
    c.setTestValue(QStringLiteral("param_RC_OVERRIDE_TIME"), 30.0);
    c.evaluate();
    QCOMPARE(c.status(), CheckStatus::Warning);
    c.setTestValue(QStringLiteral("param_RC_OVERRIDE_TIME"), GcsControlParamCheck::kLongOverrideS);
    c.evaluate();
    QCOMPARE(c.status(), CheckStatus::Passed);
}

void GcsControlParamCheckTest::testNoRcFailsafeMeansNoDetection()
{
    MockTelemetryBridge bridge;
    bridge.setConnected(true);
    bridge.setConnectionQuality(100);
    GcsControlParamCheck c(&bridge);
    aircraft(c);
    c.setTestValue(QStringLiteral("param_FS_THR_ENABLE"), 1.0);
    c.evaluate();
    QCOMPARE(c.status(), CheckStatus::Passed);
    c.setTestValue(QStringLiteral("param_FS_THR_ENABLE"), 0.0);
    c.evaluate();
    QCOMPARE(c.status(), CheckStatus::Warning);
    QVERIFY2(c.message().contains(QStringLiteral("cannot see the RC signal being lost")), qPrintable(c.message()));
}

void GcsControlParamCheckTest::testNothingReported()
{
    MockTelemetryBridge bridge;
    bridge.setConnected(true);
    bridge.setConnectionQuality(100);
    GcsControlParamCheck c(&bridge);
    c.evaluate();
    QCOMPARE(c.status(), CheckStatus::Skipped);
}

void GcsControlParamCheckTest::testNoTelemetry()
{
    GcsControlParamCheck c(nullptr);
    c.evaluate();
    QCOMPARE(c.status(), CheckStatus::Pending);
}

UT_REGISTER_TEST(GcsControlParamCheckTest)

#include "GcsControlParamCheckTest.moc"

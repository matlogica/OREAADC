/*
 Copyright (C) 2016 Quaternion Risk Management Ltd
 All rights reserved.

 This file is part of ORE, a free-software/open-source library
 for transparent pricing and risk analysis - http://opensourcerisk.org

 ORE is free software: you can redistribute it and/or modify it
 under the terms of the Modified BSD License.  You should have received a
 copy of the license along with this program.
 The license is also available online at <http://opensourcerisk.org>

 This program is distributed on the basis that it will form a useful
 contribution to risk analytics and model standardisation, but WITHOUT
 ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or
 FITNESS FOR A PARTICULAR PURPOSE. See the license for more details.
*/

#include <boost/test/unit_test.hpp>
#include <ored/portfolio/legdata.hpp>
#include <oret/toplevelfixture.hpp>

#include <boost/make_shared.hpp>

using namespace QuantLib;
using namespace ore::data;
using namespace boost::unit_test_framework;

BOOST_FIXTURE_TEST_SUITE(OREDataTestSuite, ore::test::TopLevelFixture)

BOOST_AUTO_TEST_SUITE(LegDataTests)

BOOST_AUTO_TEST_CASE(testLegDataNotionals) {

    BOOST_TEST_MESSAGE("Testing LegData Notionals...");

    vector<Real> notionals = {100.0, 200.0, 300.0};
    vector<string> dates = {"", "2015-01-01", "2016-01-01"};

    ScheduleRules sr("2014-06-01", "2016-12-01", "6M", "TARGET", "F", "F", "Forward");
    Schedule s = makeSchedule(sr);
    BOOST_CHECK_EQUAL(s.size(), 6UL);

    vector<Real> notionalsOut = buildScheduledVector(notionals, dates, s);

    // Expect 100, 100, 200, 200, 300
    BOOST_CHECK_EQUAL(notionalsOut.size(), 5UL);
    BOOST_CHECK_EQUAL(notionalsOut[0], 100);
    BOOST_CHECK_EQUAL(notionalsOut[1], 100);
    BOOST_CHECK_EQUAL(notionalsOut[2], 200);
    BOOST_CHECK_EQUAL(notionalsOut[3], 200);
    BOOST_CHECK_EQUAL(notionalsOut[4], 300);

    // Now check single value
    notionals = vector<Real>(1, 123.0);
    notionalsOut = buildScheduledVector(notionals, {}, s);
    BOOST_CHECK_EQUAL(notionalsOut.size(), 1UL);
    BOOST_CHECK_EQUAL(notionalsOut[0], 123);

    // Now check long value with no "dates" is unaffected
    notionals = {0.0, 1.0, 2.0, 3.0, 4.0, 5.0, 6.0, 7.0, 8.0, 9.0};
    notionalsOut = buildScheduledVector(notionals, {}, s);
    BOOST_CHECK_EQUAL(notionalsOut.size(), 10UL);
    for (Size i = 0; i < notionalsOut.size(); i++) {
        BOOST_CHECK_EQUAL(notionalsOut[i], (Real)i);
    }
}

BOOST_AUTO_TEST_CASE(testLegDataCashflows) {

    BOOST_TEST_MESSAGE("Testing LegData Cashflows...");

    vector<Real> amounts = {1000000.0, 2000000.0, 3000000.0};
    vector<string> dates = {"2015-01-01", "2016-01-01", "2017-01-01"};

    LegData legData(QuantLib::ext::make_shared<CashflowData>(amounts, dates), true, "EUR");
    Leg leg = makeSimpleLeg(legData);

    // Expect 100000, 200000, 300000
    BOOST_CHECK_EQUAL(leg.size(), 3);

    BOOST_CHECK_EQUAL(leg[0]->amount(), 1000000);
    BOOST_CHECK_EQUAL(leg[1]->amount(), 2000000);
    BOOST_CHECK_EQUAL(leg[2]->amount(), 3000000);

    BOOST_CHECK_EQUAL(leg[0]->date(), parseDate("2015-01-01"));
    BOOST_CHECK_EQUAL(leg[1]->date(), parseDate("2016-01-01"));
    BOOST_CHECK_EQUAL(leg[2]->date(), parseDate("2017-01-01"));
}

BOOST_AUTO_TEST_SUITE_END()

BOOST_AUTO_TEST_SUITE_END()

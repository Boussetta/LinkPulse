#include "lp_test.h"

#include "linkpulse/sampler.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
/* ---- table-driven fake data sources, shared by the scripted scenarios below ---- */

#define MAX_FAKE_STEPS 8
#define MAX_FAKE_IFACES 4

typedef struct {
    const char *name;
    uint64_t rx_bytes;
    uint64_t tx_bytes;
    bool is_loopback;
    bool is_virtual;
    bool is_filter;
} fake_iface_t;

typedef struct {
    fake_iface_t ifaces[MAX_FAKE_IFACES];
    size_t iface_count;
} fake_snapshot_t;

static fake_snapshot_t g_fake_snapshots[MAX_FAKE_STEPS];
static size_t g_fake_snapshot_index;

static uint64_t g_fake_clock_values[MAX_FAKE_STEPS];
static size_t g_fake_clock_index;

static const char *g_fake_default_iface_values[MAX_FAKE_STEPS];
static lp_status_t g_fake_default_iface_status[MAX_FAKE_STEPS];
static size_t g_fake_default_iface_index;

/* Clears all scripted provider sequences before a sampler scenario. */
static void reset_fakes(void)
{
    memset(g_fake_snapshots, 0, sizeof(g_fake_snapshots));
    g_fake_snapshot_index = 0;
    memset(g_fake_clock_values, 0, sizeof(g_fake_clock_values));
    g_fake_clock_index = 0;
    for (size_t i = 0; i < MAX_FAKE_STEPS; ++i) {
        g_fake_default_iface_values[i] = NULL;
        g_fake_default_iface_status[i] = LP_OK;
    }
    g_fake_default_iface_index = 0;
}

/* Materializes one scripted interface snapshot as heap-owned provider output. */
static lp_status_t fake_snapshot_fn(lp_iface_list_t *out)
{
    LP_CHECK(g_fake_snapshot_index < MAX_FAKE_STEPS);
    if (g_fake_snapshot_index >= MAX_FAKE_STEPS) {
        out->items = NULL;
        out->count = 0;
        return LP_ERR_IO;
    }
    const fake_snapshot_t *snap = &g_fake_snapshots[g_fake_snapshot_index];
    ++g_fake_snapshot_index;

    lp_iface_t *items = NULL;
    if (snap->iface_count > 0) {
        items = calloc(snap->iface_count, sizeof(*items));
        LP_CHECK(items != NULL);
        if (items == NULL) {
            return LP_ERR_NO_MEMORY;
        }
    }
    for (size_t i = 0; i < snap->iface_count; ++i) {
        snprintf(items[i].name, sizeof(items[i].name), "%s", snap->ifaces[i].name);
        items[i].rx_bytes = snap->ifaces[i].rx_bytes;
        items[i].tx_bytes = snap->ifaces[i].tx_bytes;
        items[i].is_loopback = snap->ifaces[i].is_loopback;
        items[i].is_virtual = snap->ifaces[i].is_virtual;
        items[i].is_filter = snap->ifaces[i].is_filter;
        items[i].is_up = true;
    }
    out->items = items;
    out->count = snap->iface_count;
    return LP_OK;
}

/* Returns the next scripted monotonic timestamp. */
static uint64_t fake_clock_fn(void)
{
    LP_CHECK(g_fake_clock_index < MAX_FAKE_STEPS);
    if (g_fake_clock_index >= MAX_FAKE_STEPS) {
        return 0;
    }
    const uint64_t value = g_fake_clock_values[g_fake_clock_index];
    ++g_fake_clock_index;
    return value;
}

/* Returns the next scripted default-route interface result. */
static lp_status_t fake_default_iface_fn(char *name_out, size_t name_cap)
{
    LP_CHECK(g_fake_default_iface_index < MAX_FAKE_STEPS);
    if (g_fake_default_iface_index >= MAX_FAKE_STEPS) {
        return LP_ERR_IO;
    }
    const lp_status_t status = g_fake_default_iface_status[g_fake_default_iface_index];
    const char *name = g_fake_default_iface_values[g_fake_default_iface_index];
    ++g_fake_default_iface_index;
    if (status != LP_OK) {
        return status;
    }
    LP_CHECK(name != NULL);
    if (name == NULL) {
        return LP_ERR_IO;
    }
    snprintf(name_out, name_cap, "%s", name);
    return LP_OK;
}

/* Wires the three scripted providers into a sampler instance. */
static void install_fakes(lp_sampler_t *sampler)
{
    const lp_sampler_sources_t sources = {fake_snapshot_fn, fake_default_iface_fn, fake_clock_fn};
    lp_sampler_set_sources(sampler, &sources);
}

/* ---- scenarios ---- */

/* Verifies manual selection and one-second byte-rate calculation. */
static void test_manual_basic_rate(void)
{
    reset_fakes();
    g_fake_snapshots[0] = (fake_snapshot_t){{{"eth0", 1000, 500, false, false, false}}, 1};
    g_fake_clock_values[0] = 0;
    g_fake_snapshots[1] = (fake_snapshot_t){{{"eth0", 1001000, 500500, false, false, false}}, 1};
    g_fake_clock_values[1] = 1000000000ULL; /* 1 second later */

    lp_sampler_t sampler;
    lp_sampler_config_t config = {LP_IFACE_SELECT_MANUAL, "eth0", false};
    lp_sampler_init(&sampler, &config);
    install_fakes(&sampler);

    lp_rate_sample_t sample;
    LP_CHECK(lp_sampler_poll(&sampler, &sample) == LP_OK);
    LP_CHECK(sample.rx_bytes_per_sec == 0); /* no rate on the first sample */
    LP_CHECK(sample.tx_bytes_per_sec == 0);

    LP_CHECK(lp_sampler_poll(&sampler, &sample) == LP_OK);
    LP_CHECK(sample.rx_bytes_per_sec == 1000000);
    LP_CHECK(sample.tx_bytes_per_sec == 500000);
}

/* Verifies a counter reset yields one zero sample before rates resume. */
static void test_counter_reset_yields_zero_then_resumes(void)
{
    reset_fakes();
    g_fake_snapshots[0] = (fake_snapshot_t){{{"eth0", 5000, 1000, false, false, false}}, 1};
    g_fake_clock_values[0] = 0;
    /* Adapter replaced/reset: counters drop below the baseline. */
    g_fake_snapshots[1] = (fake_snapshot_t){{{"eth0", 100, 50, false, false, false}}, 1};
    g_fake_clock_values[1] = 1000000000ULL;
    g_fake_snapshots[2] = (fake_snapshot_t){{{"eth0", 2100, 1050, false, false, false}}, 1};
    g_fake_clock_values[2] = 2000000000ULL;

    lp_sampler_t sampler;
    lp_sampler_config_t config = {LP_IFACE_SELECT_MANUAL, "eth0", false};
    lp_sampler_init(&sampler, &config);
    install_fakes(&sampler);

    lp_rate_sample_t sample;
    LP_CHECK(lp_sampler_poll(&sampler, &sample) == LP_OK);

    LP_CHECK(lp_sampler_poll(&sampler, &sample) == LP_OK);
    LP_CHECK(sample.rx_bytes_per_sec ==
             0); /* reset absorbed, not a huge negative-turned-huge rate */
    LP_CHECK(sample.tx_bytes_per_sec == 0);

    LP_CHECK(lp_sampler_poll(&sampler, &sample) == LP_OK);
    LP_CHECK(sample.rx_bytes_per_sec == 2000);
    LP_CHECK(sample.tx_bytes_per_sec == 1000);
}

/* Verifies RX and TX resets are handled independently. */
static void test_one_counter_reset_does_not_suppress_the_other(void)
{
    reset_fakes();
    g_fake_snapshots[0] = (fake_snapshot_t){{{"eth0", 5000, 1000, false, false, false}}, 1};
    g_fake_clock_values[0] = 0;
    /* Only RX resets; TX keeps counting up normally -- TX's real growth must
       still be reported even though RX is absorbed as a reset this poll. */
    g_fake_snapshots[1] = (fake_snapshot_t){{{"eth0", 100, 1500, false, false, false}}, 1};
    g_fake_clock_values[1] = 1000000000ULL;

    lp_sampler_t sampler;
    lp_sampler_config_t config = {LP_IFACE_SELECT_MANUAL, "eth0", false};
    lp_sampler_init(&sampler, &config);
    install_fakes(&sampler);

    lp_rate_sample_t sample;
    LP_CHECK(lp_sampler_poll(&sampler, &sample) == LP_OK);

    LP_CHECK(lp_sampler_poll(&sampler, &sample) == LP_OK);
    LP_CHECK(sample.rx_bytes_per_sec == 0);   /* RX reset absorbed */
    LP_CHECK(sample.tx_bytes_per_sec == 500); /* TX's real delta, not suppressed by RX */
}

/* Verifies all-mode filtering excludes loopback and virtual adapters by default. */
static void test_all_mode_excludes_loopback_and_virtual(void)
{
    reset_fakes();
    g_fake_snapshots[0] = (fake_snapshot_t){{
                                                {"lo", 10, 10, true, false, false},
                                                {"eth0", 100, 50, false, false, false},
                                                {"vEthernet", 999, 999, false, true, false},
                                            },
                                            3};
    g_fake_clock_values[0] = 0;
    g_fake_snapshots[1] = (fake_snapshot_t){{
                                                {"lo", 10, 10, true, false, false},
                                                {"eth0", 2100, 1050, false, false, false},
                                                {"vEthernet", 999, 999, false, true, false},
                                            },
                                            3};
    g_fake_clock_values[1] = 1000000000ULL;

    lp_sampler_t sampler;
    lp_sampler_config_t config = {LP_IFACE_SELECT_ALL, "", false};
    lp_sampler_init(&sampler, &config);
    install_fakes(&sampler);

    lp_rate_sample_t sample;
    LP_CHECK(lp_sampler_poll(&sampler, &sample) == LP_OK);
    LP_CHECK(lp_sampler_poll(&sampler, &sample) == LP_OK);
    LP_CHECK(sample.rx_bytes_per_sec == 2000);
    LP_CHECK(sample.tx_bytes_per_sec == 1000);
}

/* Verifies a newly appearing adapter cannot mask an existing adapter's delta. */
static void test_all_mode_new_iface_does_not_mask_existing_traffic(void)
{
    reset_fakes();
    /* Only eth0 present initially. */
    g_fake_snapshots[0] = (fake_snapshot_t){{{"eth0", 100, 50, false, false, false}}, 1};
    g_fake_clock_values[0] = 0;
    /* A second adapter appears mid-run, bringing its own pre-existing counters.
       eth0's real traffic must still be counted; only eth1 (brand new, no
       baseline yet) should contribute 0 this round. */
    g_fake_snapshots[1] = (fake_snapshot_t){{
                                                {"eth0", 150, 75, false, false, false},
                                                {"eth1", 500000, 250000, false, false, false},
                                            },
                                            2};
    g_fake_clock_values[1] = 1000000000ULL;
    g_fake_snapshots[2] = (fake_snapshot_t){{
                                                {"eth0", 250, 175, false, false, false},
                                                {"eth1", 501000, 250500, false, false, false},
                                            },
                                            2};
    g_fake_clock_values[2] = 2000000000ULL;

    lp_sampler_t sampler;
    lp_sampler_config_t config = {LP_IFACE_SELECT_ALL, "", false};
    lp_sampler_init(&sampler, &config);
    install_fakes(&sampler);

    lp_rate_sample_t sample;
    LP_CHECK(lp_sampler_poll(&sampler, &sample) == LP_OK);

    LP_CHECK(lp_sampler_poll(&sampler, &sample) == LP_OK);
    LP_CHECK(sample.rx_bytes_per_sec == 50); /* eth0's real delta; eth1 is new, contributes 0 */
    LP_CHECK(sample.tx_bytes_per_sec == 25);

    LP_CHECK(lp_sampler_poll(&sampler, &sample) == LP_OK);
    LP_CHECK(sample.rx_bytes_per_sec == 1100); /* (100+1000) bytes over 1s, both now tracked */
    LP_CHECK(sample.tx_bytes_per_sec == 600);  /* (100+500) bytes over 1s */
}

/* Verifies independent baselines preserve traffic from unaffected adapters. */
static void test_all_mode_one_iface_reset_does_not_mask_another(void)
{
    reset_fakes();
    g_fake_snapshots[0] = (fake_snapshot_t){{
                                                {"eth0", 5000, 1000, false, false, false},
                                                {"eth1", 100, 100, false, false, false},
                                            },
                                            2};
    g_fake_clock_values[0] = 0;
    /* eth0's counters reset (adapter replaced); eth1 keeps growing normally.
       A single combined-sum baseline could let eth1's increase mask eth0's
       reset (or vice versa); each must be judged on its own counters. */
    g_fake_snapshots[1] = (fake_snapshot_t){{
                                                {"eth0", 50, 20, false, false, false},
                                                {"eth1", 1100, 600, false, false, false},
                                            },
                                            2};
    g_fake_clock_values[1] = 1000000000ULL;
    g_fake_snapshots[2] = (fake_snapshot_t){{
                                                {"eth0", 250, 120, false, false, false},
                                                {"eth1", 2100, 1100, false, false, false},
                                            },
                                            2};
    g_fake_clock_values[2] = 2000000000ULL;

    lp_sampler_t sampler;
    lp_sampler_config_t config = {LP_IFACE_SELECT_ALL, "", false};
    lp_sampler_init(&sampler, &config);
    install_fakes(&sampler);

    lp_rate_sample_t sample;
    LP_CHECK(lp_sampler_poll(&sampler, &sample) == LP_OK);

    LP_CHECK(lp_sampler_poll(&sampler, &sample) == LP_OK);
    /* eth0 contributes 0 (its own reset absorbed); eth1's real 1000/500 delta
       still counts -- one interface's reset must never zero another's traffic. */
    LP_CHECK(sample.rx_bytes_per_sec == 1000);
    LP_CHECK(sample.tx_bytes_per_sec == 500);

    LP_CHECK(lp_sampler_poll(&sampler, &sample) == LP_OK);
    LP_CHECK(sample.rx_bytes_per_sec == 1200); /* (200+1000) bytes over 1s */
    LP_CHECK(sample.tx_bytes_per_sec == 600);  /* (100+500) bytes over 1s */
}

/* Verifies automatic route changes establish a fresh counter baseline. */
static void test_auto_mode_resets_baseline_on_iface_change(void)
{
    reset_fakes();
    g_fake_default_iface_values[0] = "wifi";
    g_fake_snapshots[0] = (fake_snapshot_t){{{"wifi", 1000, 1000, false, false, false}}, 1};
    g_fake_clock_values[0] = 0;

    g_fake_default_iface_values[1] = "eth0"; /* default route switched adapters */
    g_fake_snapshots[1] = (fake_snapshot_t){{{"eth0", 50, 50, false, false, false}}, 1};
    g_fake_clock_values[1] = 1000000000ULL;

    g_fake_default_iface_values[2] = "eth0";
    g_fake_snapshots[2] = (fake_snapshot_t){{{"eth0", 3050, 1550, false, false, false}}, 1};
    g_fake_clock_values[2] = 2000000000ULL;

    lp_sampler_t sampler;
    lp_sampler_config_t config = {LP_IFACE_SELECT_AUTO, "", false};
    lp_sampler_init(&sampler, &config);
    install_fakes(&sampler);

    lp_rate_sample_t sample;
    LP_CHECK(lp_sampler_poll(&sampler, &sample) == LP_OK);

    LP_CHECK(lp_sampler_poll(&sampler, &sample) == LP_OK);
    LP_CHECK(sample.rx_bytes_per_sec == 0); /* interface changed: fresh baseline, no rate yet */
    LP_CHECK(sample.tx_bytes_per_sec == 0);

    LP_CHECK(lp_sampler_poll(&sampler, &sample) == LP_OK);
    LP_CHECK(sample.rx_bytes_per_sec == 3000);
    LP_CHECK(sample.tx_bytes_per_sec == 1500);
}

/* Verifies default-route lookup failures are returned to the caller. */
static void test_auto_mode_propagates_default_route_failure(void)
{
    reset_fakes();
    g_fake_default_iface_status[0] = LP_ERR_NOT_FOUND;
    g_fake_snapshots[0] = (fake_snapshot_t){{{0}}, 0}; /* not consulted before the failure */
    g_fake_clock_values[0] = 0;

    lp_sampler_t sampler;
    lp_sampler_config_t config = {LP_IFACE_SELECT_AUTO, "", false};
    lp_sampler_init(&sampler, &config);
    install_fakes(&sampler);

    lp_rate_sample_t sample;
    LP_CHECK(lp_sampler_poll(&sampler, &sample) == LP_ERR_NOT_FOUND);
}

/* Verifies manual selection reports an absent interface explicitly. */
static void test_manual_mode_missing_interface_is_not_found(void)
{
    reset_fakes();
    g_fake_snapshots[0] = (fake_snapshot_t){{{"eth0", 100, 100, false, false, false}}, 1};
    g_fake_clock_values[0] = 0;

    lp_sampler_t sampler;
    lp_sampler_config_t config = {LP_IFACE_SELECT_MANUAL, "wifi", false}; /* not present */
    lp_sampler_init(&sampler, &config);
    install_fakes(&sampler);

    lp_rate_sample_t sample;
    LP_CHECK(lp_sampler_poll(&sampler, &sample) == LP_ERR_NOT_FOUND);
}

/* Verifies polling rejects an incompletely wired sampler. */
static void test_poll_rejects_missing_sources(void)
{
    reset_fakes();

    lp_sampler_t sampler;
    lp_sampler_config_t config = {LP_IFACE_SELECT_MANUAL, "eth0", false};
    lp_sampler_init(&sampler, &config); /* sources left unset */

    lp_rate_sample_t sample;
    LP_CHECK(lp_sampler_poll(&sampler, &sample) == LP_ERR_INVALID_ARG);
}

/* Verifies history reads reject invalid output arguments. */
static void test_history_rejects_null_and_zero_cap(void)
{
    reset_fakes();
    g_fake_snapshots[0] = (fake_snapshot_t){{{"eth0", 100, 100, false, false, false}}, 1};
    g_fake_clock_values[0] = 0;

    lp_sampler_t sampler;
    lp_sampler_config_t config = {LP_IFACE_SELECT_MANUAL, "eth0", false};
    lp_sampler_init(&sampler, &config);
    install_fakes(&sampler);

    lp_rate_sample_t sample;
    LP_CHECK(lp_sampler_poll(&sampler, &sample) == LP_OK);

    lp_rate_sample_t buffer[1];
    LP_CHECK(lp_sampler_history(&sampler, buffer, 0) == 0);
    LP_CHECK(lp_sampler_history(&sampler, NULL, 1) == 0);
    LP_CHECK(lp_sampler_history(NULL, buffer, 1) == 0);
}

/* ---- history ring buffer: procedural fakes, independent of the table above ---- */

static uint64_t g_hist_clock_ns;
static uint64_t g_hist_rx_bytes;

/* Produces a monotonically growing fake stream for ring-buffer testing. */
static lp_status_t hist_snapshot_fn(lp_iface_list_t *out)
{
    lp_iface_t *items = calloc(1, sizeof(*items));
    LP_CHECK(items != NULL);
    if (items == NULL) {
        return LP_ERR_NO_MEMORY;
    }
    snprintf(items[0].name, sizeof(items[0].name), "eth0");
    items[0].rx_bytes = g_hist_rx_bytes;
    items[0].tx_bytes = g_hist_rx_bytes;
    items[0].is_up = true;
    g_hist_rx_bytes += 100;

    out->items = items;
    out->count = 1;
    return LP_OK;
}

/* Advances the history test clock by one second per sample. */
static uint64_t hist_clock_fn(void)
{
    const uint64_t value = g_hist_clock_ns;
    g_hist_clock_ns += 1000000000ULL;
    return value;
}

/* Verifies bounded history retains chronological newest samples after wrapping. */
static void test_history_wraps_at_capacity(void)
{
    g_hist_clock_ns = 0;
    g_hist_rx_bytes = 0;

    lp_sampler_t sampler;
    lp_sampler_config_t config = {LP_IFACE_SELECT_MANUAL, "eth0", false};
    lp_sampler_init(&sampler, &config);
    const lp_sampler_sources_t sources = {hist_snapshot_fn, NULL, hist_clock_fn};
    lp_sampler_set_sources(&sampler, &sources);

    const size_t total_polls = LP_SAMPLER_HISTORY_CAP + 5;
    lp_rate_sample_t sample;
    for (size_t i = 0; i < total_polls; ++i) {
        LP_CHECK(lp_sampler_poll(&sampler, &sample) == LP_OK);
    }

    lp_rate_sample_t history[LP_SAMPLER_HISTORY_CAP];
    const size_t count = lp_sampler_history(&sampler, history, LP_SAMPLER_HISTORY_CAP);
    LP_CHECK(count == LP_SAMPLER_HISTORY_CAP);
    LP_CHECK(history[count - 1].timestamp_ns == (total_polls - 1) * 1000000000ULL);
    for (size_t i = 1; i < count; ++i) {
        LP_CHECK(history[i].timestamp_ns > history[i - 1].timestamp_ns);
    }

    lp_rate_sample_t partial[3];
    LP_CHECK(lp_sampler_history(&sampler, partial, 3) == 3);
    /* A partial request must return the most recent samples, not the oldest. */
    LP_CHECK(partial[2].timestamp_ns == history[count - 1].timestamp_ns);
    LP_CHECK(partial[1].timestamp_ns == history[count - 2].timestamp_ns);
    LP_CHECK(partial[0].timestamp_ns == history[count - 3].timestamp_ns);
}

/* Verifies packet-filter rows never add to ALL-mode totals, even with virtual
   adapters included, because they repeat their base adapter's bytes. */
static void test_all_mode_never_counts_filter_interfaces(void)
{
    reset_fakes();
    g_fake_snapshots[0] = (fake_snapshot_t){{
                                                {"eth0", 100, 50, false, false, false},
                                                {"eth0-WFP", 100, 50, false, true, true},
                                                {"vEthernet", 10, 10, false, true, false},
                                            },
                                            3};
    g_fake_clock_values[0] = 0;
    g_fake_snapshots[1] = (fake_snapshot_t){{
                                                {"eth0", 2100, 1050, false, false, false},
                                                {"eth0-WFP", 2100, 1050, false, true, true},
                                                {"vEthernet", 110, 10, false, true, false},
                                            },
                                            3};
    g_fake_clock_values[1] = 1000000000ULL;

    lp_sampler_t sampler;
    lp_sampler_config_t config = {LP_IFACE_SELECT_ALL, "", true};
    lp_sampler_init(&sampler, &config);
    install_fakes(&sampler);

    lp_rate_sample_t sample;
    LP_CHECK(lp_sampler_poll(&sampler, &sample) == LP_OK);
    LP_CHECK(lp_sampler_poll(&sampler, &sample) == LP_OK);
    LP_CHECK(sample.rx_bytes_per_sec == 2100); /* eth0 + vEthernet, not the filter copy */
    LP_CHECK(sample.tx_bytes_per_sec == 1000);
}

/* Verifies a poll with no elapsed time keeps its bytes for the next sample. */
static void test_zero_elapsed_poll_keeps_baselines(void)
{
    reset_fakes();
    g_fake_snapshots[0] = (fake_snapshot_t){{{"eth0", 1000, 1000, false, false, false}}, 1};
    g_fake_clock_values[0] = 0;
    g_fake_snapshots[1] = (fake_snapshot_t){{{"eth0", 2000, 1500, false, false, false}}, 1};
    g_fake_clock_values[1] = 1000000000ULL;
    g_fake_snapshots[2] = (fake_snapshot_t){{{"eth0", 3000, 2000, false, false, false}}, 1};
    g_fake_clock_values[2] = 1000000000ULL; /* same reading as the previous poll */
    g_fake_snapshots[3] = (fake_snapshot_t){{{"eth0", 4000, 2500, false, false, false}}, 1};
    g_fake_clock_values[3] = 2000000000ULL;

    lp_sampler_t sampler;
    lp_sampler_config_t config = {LP_IFACE_SELECT_MANUAL, "eth0", false};
    lp_sampler_init(&sampler, &config);
    install_fakes(&sampler);

    lp_rate_sample_t sample;
    LP_CHECK(lp_sampler_poll(&sampler, &sample) == LP_OK);
    LP_CHECK(lp_sampler_poll(&sampler, &sample) == LP_OK);
    LP_CHECK(sample.rx_bytes_per_sec == 1000);

    LP_CHECK(lp_sampler_poll(&sampler, &sample) == LP_OK);
    LP_CHECK(sample.rx_bytes_per_sec == 1000); /* previous sample repeated */
    LP_CHECK(sample.timestamp_ns == 1000000000ULL);
    lp_rate_sample_t history[4];
    LP_CHECK(lp_sampler_history(&sampler, history, 4) == 2); /* nothing appended */

    LP_CHECK(lp_sampler_poll(&sampler, &sample) == LP_OK);
    LP_CHECK(sample.rx_bytes_per_sec == 2000); /* 2000 -> 4000 over one second */
    LP_CHECK(sample.tx_bytes_per_sec == 1000);
}

/* Verifies an interface that comes back after NOT_FOUND starts a fresh baseline. */
static void test_poll_after_not_found_starts_fresh_baseline(void)
{
    reset_fakes();
    g_fake_snapshots[0] = (fake_snapshot_t){{{"eth0", 1000, 1000, false, false, false}}, 1};
    g_fake_clock_values[0] = 0;
    g_fake_snapshots[1] = (fake_snapshot_t){{{"wifi", 1, 1, false, false, false}}, 1};
    g_fake_clock_values[1] = 1000000000ULL;
    g_fake_snapshots[2] = (fake_snapshot_t){{{"eth0", 900000, 900000, false, false, false}}, 1};
    g_fake_clock_values[2] = 2000000000ULL;
    g_fake_snapshots[3] = (fake_snapshot_t){{{"eth0", 901000, 900500, false, false, false}}, 1};
    g_fake_clock_values[3] = 3000000000ULL;

    lp_sampler_t sampler;
    lp_sampler_config_t config = {LP_IFACE_SELECT_MANUAL, "eth0", false};
    lp_sampler_init(&sampler, &config);
    install_fakes(&sampler);

    lp_rate_sample_t sample;
    LP_CHECK(lp_sampler_poll(&sampler, &sample) == LP_OK);
    LP_CHECK(lp_sampler_poll(&sampler, &sample) == LP_ERR_NOT_FOUND);
    LP_CHECK(lp_sampler_poll(&sampler, &sample) == LP_OK);
    LP_CHECK(sample.rx_bytes_per_sec == 0); /* no diff against the stale baseline */
    LP_CHECK(lp_sampler_poll(&sampler, &sample) == LP_OK);
    LP_CHECK(sample.rx_bytes_per_sec == 1000);
    LP_CHECK(sample.tx_bytes_per_sec == 500);
}

/* ---- many-interface source for ALL-mode table capacity ---- */

static unsigned g_many_first;
static unsigned g_many_count;
static uint64_t g_many_rx;
static uint64_t g_many_clock_ns;

/* Reports interfaces if<first>..if<first+count-1>, all with the same counters. */
static lp_status_t many_snapshot_fn(lp_iface_list_t *out)
{
    lp_iface_t *items = calloc(g_many_count, sizeof(*items));
    LP_CHECK(items != NULL);
    if (items == NULL) {
        return LP_ERR_NO_MEMORY;
    }
    for (unsigned i = 0; i < g_many_count; ++i) {
        snprintf(items[i].name, sizeof(items[i].name), "if%u", g_many_first + i);
        items[i].rx_bytes = g_many_rx;
        items[i].is_up = true;
    }
    out->items = items;
    out->count = g_many_count;
    return LP_OK;
}

/* Advances the many-interface test clock by one second per poll. */
static uint64_t many_clock_fn(void)
{
    const uint64_t value = g_many_clock_ns;
    g_many_clock_ns += 1000000000ULL;
    return value;
}

/* Prepares an ALL-mode sampler wired to the many-interface source. */
static void init_many_sampler(lp_sampler_t *sampler)
{
    g_many_first = 0;
    g_many_count = 0;
    g_many_rx = 0;
    g_many_clock_ns = 0;
    lp_sampler_config_t config = {LP_IFACE_SELECT_ALL, "", false};
    lp_sampler_init(sampler, &config);
    const lp_sampler_sources_t sources = {many_snapshot_fn, NULL, many_clock_fn};
    lp_sampler_set_sources(sampler, &sources);
}

/* Verifies a full table still counts the interfaces it tracks. */
static void test_all_mode_overflow_counts_tracked_interfaces(void)
{
    lp_sampler_t sampler;
    init_many_sampler(&sampler);
    g_many_count = LP_SAMPLER_MAX_TRACKED_IFACES + 1;

    lp_rate_sample_t sample;
    LP_CHECK(lp_sampler_poll(&sampler, &sample) == LP_OK);
    g_many_rx = 1000;
    LP_CHECK(lp_sampler_poll(&sampler, &sample) == LP_OK);
    LP_CHECK(sample.rx_bytes_per_sec == 1000ULL * LP_SAMPLER_MAX_TRACKED_IFACES);
}

/* Verifies a vanished interface frees its slot for one appearing in the same poll. */
static void test_all_mode_evicts_before_inserting(void)
{
    lp_sampler_t sampler;
    init_many_sampler(&sampler);
    g_many_count = LP_SAMPLER_MAX_TRACKED_IFACES;

    lp_rate_sample_t sample;
    LP_CHECK(lp_sampler_poll(&sampler, &sample) == LP_OK); /* if0..if31: table full */
    g_many_first = 1;                                      /* if0 leaves, if32 joins */
    LP_CHECK(lp_sampler_poll(&sampler, &sample) == LP_OK);
    g_many_rx = 1000;
    LP_CHECK(lp_sampler_poll(&sampler, &sample) == LP_OK);
    /* if32 was admitted last poll, so all 32 interfaces report a delta now. */
    LP_CHECK(sample.rx_bytes_per_sec == 1000ULL * LP_SAMPLER_MAX_TRACKED_IFACES);
}

/* Runs the sampler's selection, reset, failure, and history scenarios. */
int main(void)
{
    test_manual_basic_rate();
    test_counter_reset_yields_zero_then_resumes();
    test_one_counter_reset_does_not_suppress_the_other();
    test_all_mode_excludes_loopback_and_virtual();
    test_all_mode_new_iface_does_not_mask_existing_traffic();
    test_all_mode_one_iface_reset_does_not_mask_another();
    test_auto_mode_resets_baseline_on_iface_change();
    test_auto_mode_propagates_default_route_failure();
    test_manual_mode_missing_interface_is_not_found();
    test_poll_rejects_missing_sources();
    test_history_rejects_null_and_zero_cap();
    test_history_wraps_at_capacity();
    test_all_mode_never_counts_filter_interfaces();
    test_zero_elapsed_poll_keeps_baselines();
    test_poll_after_not_found_starts_fresh_baseline();
    test_all_mode_overflow_counts_tracked_interfaces();
    test_all_mode_evicts_before_inserting();
    LP_TEST_RETURN();
}

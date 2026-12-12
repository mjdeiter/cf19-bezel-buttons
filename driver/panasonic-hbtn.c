/*
 *  Panasonic Tablet Button driver
 *  (C) 2012 Heiher <admin@heiher.info>
 *
 *  derived from panasonic-laptop.c, Copyright (C) 2002-2004 John Belmonte
 *
 *  This program is free software; you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License version 2 as
 *  published by the Free Software Foundation.
 *
 *  This program is distributed in the hope that it will be useful,
 *  but WITHOUT ANY WARRANTY; without even the implied warranty of
 *  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 *  GNU General Public License for more details.
 *
 *  --- Patched 2026-07 for 6.x kernels by mjdeiter ---
 *  Original source: https://github.com/hevz/panasonic-hbtn
 *    1. acpi_driver.ops.remove changed from returning int to void (~5.9+).
 *    2. sparse_keymap_free() no longer exists (keymap is devm-managed).
 *
 *  --- Ported 2026-12 to a platform driver by mjdeiter (v1.1) ---
 *  Linux 7.3 removed struct acpi_driver / acpi_bus_register_driver(), so the
 *  v1.0 source no longer builds. The kernel already creates a platform device
 *  for the MAT001F/MAT0020 ACPI node, so this version binds to it through
 *  .acpi_match_table and installs the ACPI notify handler itself.
 *  The input device name, key map and netlink events are unchanged, so the
 *  action daemon works with either version. Requires kernel 6.6 or newer
 *  (acpi_dev_install_notify_handler); for older kernels use repo commit c5673f5.
 */

#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/init.h>
#include <linux/types.h>
#include <linux/slab.h>
#include <linux/version.h>
#include <linux/acpi.h>
#include <linux/platform_device.h>
#include <linux/input.h>
#include <linux/input/sparse-keymap.h>

#if LINUX_VERSION_CODE < KERNEL_VERSION(6, 6, 0)
#error "panasonic-hbtn v1.1 needs kernel 6.6+; use the v1.0 source (repo commit c5673f5) on older kernels"
#endif

MODULE_AUTHOR("Heiher");
MODULE_DESCRIPTION("ACPI Tablet Button driver for Panasonic CF-18/19 laptops");
MODULE_LICENSE("GPL");
MODULE_VERSION("1.1");

#define METHOD_HBTN_QUERY   "HINF"
#define HBTN_NOTIFY         0x80

#define ACPI_PCC_DRIVER_NAME    "Panasonic Tablet Button Support"
#define ACPI_PCC_CLASS          "pcc"
#define ACPI_PCC_INPUT_PHYS     "panasonic/hbtn0"

static const struct acpi_device_id pcc_device_ids[] = {
    { "MAT001F", 0 },
    { "MAT0020", 0 },
    { "", 0 },
};
MODULE_DEVICE_TABLE(acpi, pcc_device_ids);

static const struct key_entry panasonic_keymap[] = {
    { KE_KEY, 0x0, { KEY_RESERVED } },
    { KE_KEY, 0x4, { KEY_SCREENLOCK } },
    { KE_KEY, 0x6, { KEY_DIRECTION } },
    { KE_KEY, 0x8, { KEY_ENTER } },
    { KE_KEY, 0xA, { KEY_KEYBOARD } },
    { KE_END, 0 }
};

struct pcc_acpi {
    acpi_handle         handle;
    struct acpi_device  *device;
    struct input_dev    *input_dev;
};

static void acpi_pcc_generate_keyinput(struct pcc_acpi *pcc)
{
    struct input_dev *hotk_input_dev = pcc->input_dev;
    acpi_status rc;
    unsigned long long result;
    struct key_entry *ke;

    rc = acpi_evaluate_integer(pcc->handle, METHOD_HBTN_QUERY, NULL, &result);
    if (ACPI_FAILURE(rc)) {
        dev_dbg(&pcc->device->dev, "error getting hbtn status\n");
        return;
    }

    acpi_bus_generate_netlink_event(ACPI_PCC_CLASS, dev_name(&pcc->device->dev),
                                    HBTN_NOTIFY, result);

    ke = sparse_keymap_entry_from_scancode(hotk_input_dev, result & 0xe);
    if (!ke) {
        dev_dbg(&pcc->device->dev, "unknown hbtn event: %llu\n", result);
        return;
    }

    sparse_keymap_report_entry(hotk_input_dev, ke, (result & 0x1) ? 0 : 1, false);
}

static void acpi_pcc_hbtn_notify(acpi_handle handle, u32 event, void *data)
{
    struct pcc_acpi *pcc = data;

    if (event == HBTN_NOTIFY)
        acpi_pcc_generate_keyinput(pcc);
}

static int acpi_pcc_init_input(struct pcc_acpi *pcc)
{
    struct input_dev *input_dev;
    int error;

    input_dev = input_allocate_device();
    if (!input_dev)
        return -ENOMEM;

    input_dev->name = ACPI_PCC_DRIVER_NAME;
    input_dev->phys = ACPI_PCC_INPUT_PHYS;
    input_dev->id.bustype = BUS_HOST;
    input_dev->id.vendor = 0x0001;
    input_dev->id.product = 0x0001;
    input_dev->id.version = 0x0100;

    error = sparse_keymap_setup(input_dev, panasonic_keymap, NULL);
    if (error)
        goto err_free_dev;

    error = input_register_device(input_dev);
    if (error)
        goto err_free_dev;

    pcc->input_dev = input_dev;
    return 0;

err_free_dev:
    input_free_device(input_dev);
    return error;
}

static int acpi_pcc_hbtn_probe(struct platform_device *pdev)
{
    struct acpi_device *adev = ACPI_COMPANION(&pdev->dev);
    struct pcc_acpi *pcc;
    int result;

    if (!adev)
        return -ENODEV;

    pcc = devm_kzalloc(&pdev->dev, sizeof(*pcc), GFP_KERNEL);
    if (!pcc)
        return -ENOMEM;

    pcc->device = adev;
    pcc->handle = adev->handle;
    platform_set_drvdata(pdev, pcc);

    result = acpi_pcc_init_input(pcc);
    if (result) {
        dev_err(&pdev->dev, "error installing keyinput handler\n");
        return result;
    }

    result = acpi_dev_install_notify_handler(adev, ACPI_DEVICE_NOTIFY,
                                             acpi_pcc_hbtn_notify, pcc);
    if (result) {
        dev_err(&pdev->dev, "error installing notify handler\n");
        input_unregister_device(pcc->input_dev);
        return result;
    }

    return 0;
}

static void acpi_pcc_hbtn_remove(struct platform_device *pdev)
{
    struct pcc_acpi *pcc = platform_get_drvdata(pdev);

    acpi_dev_remove_notify_handler(pcc->device, ACPI_DEVICE_NOTIFY,
                                   acpi_pcc_hbtn_notify);
    input_unregister_device(pcc->input_dev);
}

static struct platform_driver acpi_pcc_driver = {
    .probe  = acpi_pcc_hbtn_probe,
#if LINUX_VERSION_CODE < KERNEL_VERSION(6, 11, 0)
    .remove_new = acpi_pcc_hbtn_remove,
#else
    .remove = acpi_pcc_hbtn_remove,
#endif
    .driver = {
        .name             = "panasonic-hbtn",
        .acpi_match_table = pcc_device_ids,
    },
};
module_platform_driver(acpi_pcc_driver);

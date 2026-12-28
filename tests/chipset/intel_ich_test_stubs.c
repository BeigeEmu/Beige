/*
 * Beige: link stubs for tests/chipset/intel_ich_test.c, made from the
 * linker's undefined symbols: the devices intel_ich2.c adds and the
 * functions it calls outside, all doing nothing (device_add() and the
 * UHCI's create return NULL; reads return 0).
 */
char ac97_ich_device[512];
long long ac97_ich_pci_read(void) { return 0; }
long long ac97_ich_pci_write(void) { return 0; }
long long ac97_ich_set_disabled(void) { return 0; }
long long ac97_ich_set_slot(void) { return 0; }
long long ac97_ich_set_variant(void) { return 0; }
long long acpi_ich_bios_write(void) { return 0; }
long long acpi_ich_device_trap(void) { return 0; }
long long acpi_ich_set_gpi_rout(void) { return 0; }
long long acpi_ich_set_no_reboot(void) { return 0; }
long long acpi_ich_set_rates(void) { return 0; }
long long acpi_ich_set_tco_hook(void) { return 0; }
long long acpi_ich_set_type(void) { return 0; }
long long acpi_ich_smbus_smi(void) { return 0; }
long long acpi_ich_trap_wanted(void) { return 0; }
long long acpi_ich_usb_legacy(void) { return 0; }
char acpi_intel_ich2_device[512];
long long acpi_set_irq_line(void) { return 0; }
long long acpi_set_nvr(void) { return 0; }
long long acpi_set_sci_hook(void) { return 0; }
long long acpi_set_slot(void) { return 0; }
long long acpi_set_trap_update(void) { return 0; }
long long acpi_update_io_mapping(void) { return 0; }
char acpi_wake_resetting[512];
char alt_access[512];
long long cpu_set_isa_pci_div(void) { return 0; }
long long device_add(void) { return 0; }
long long device_add_inst(void) { return 0; }
long long device_add_params(void) { return 0; }
long long dma_alias_set(void) { return 0; }
char flash_bios_write_gate[512];
char flash_bios_write_gate_priv[512];
char ich_smbus_device[512];
char ide_drives[512];
long long ide_handlers(void) { return 0; }
long long io_removehandler(void) { return 0; }
long long io_sethandler(void) { return 0; }
long long io_trap_add(void) { return 0; }
long long io_trap_remap(void) { return 0; }
long long io_trap_remove(void) { return 0; }
long long ioapic_chip_irq(void) { return 0; }
long long ioapic_set_window_enabled(void) { return 0; }
char nvr_at_device[512];
long long nvr_at_handler(void) { return 0; }
long long nvr_at_set_upper_alias(void) { return 0; }
long long nvr_wp_set(void) { return 0; }
long long pci_add_card(void) { return 0; }
long long pci_irq(void) { return 0; }
long long pci_set_irq_routing(void) { return 0; }
long long picint_common(void) { return 0; }
int (*pcpci_route_hook)(void *priv, unsigned char ch);
void *pcpci_route_priv;
char port_92_pci_device[512];
char sff8038i_device[512];
long long sff_bus_master_handler(void) { return 0; }
long long sff_bus_master_reset(void) { return 0; }
long long sff_set_irq_line(void) { return 0; }
long long sff_set_irq_mode(void) { return 0; }
long long sff_set_irq_pin(void) { return 0; }
long long sff_set_slot(void) { return 0; }
long long smbus_piix4_remap(void) { return 0; }
long long smbus_piix4_set_hostc(void) { return 0; }
long long smbus_piix4_set_irq_hook(void) { return 0; }
long long smbus_piix4_set_no_slave(void) { return 0; }
long long smbus_piix4_set_smi_hook(void) { return 0; }
long long sst_set_top_swap(void) { return 0; }
long long uhci_onboard_close(void) { return 0; }
long long uhci_onboard_create(void) { return 0; }
long long uhci_onboard_reset(void) { return 0; }
long long uhci_onboard_set_irq(void) { return 0; }
long long uhci_onboard_set_subsys(void) { return 0; }
long long uhci_pci_read(void) { return 0; }
long long uhci_pci_write(void) { return 0; }

/* What the ICH2's remaining items (ich2-rest) call outside the chip. */
long long acpi_ich_pirq_activity(void) { return 0; }
long long acpi_ich_set_gpi(void) { return 0; }
long long acpi_ich_set_gpi_pin_hook(void) { return 0; }
int fpu_ferr_irq_off;
long long io_set_float_hook(void) { return 0; }
long long io_set_floated(void) { return 0; }
void *pci_pirq_activity_hook;
void *pci_pirq_activity_priv;
long long pic_kbd_latch(void) { return 0; }
long long pic_mouse_latch(void) { return 0; }
long long pic_set_serirq_block(void) { return 0; }

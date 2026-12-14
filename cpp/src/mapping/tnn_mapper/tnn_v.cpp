/******************************************************************************
 * Copyright (C) 2025 Rebecca Pelke                                           *
 * All Rights Reserved                                                        *
 *                                                                            *
 * This work is licensed under the terms described in the LICENSE file        *
 * found in the root directory of this source tree.                           *
 ******************************************************************************/
#include "mapping/tnn_mapper/tnn_v.h"
#include "helper/config.h"

#include <iostream>

namespace nq {

MapperTnnV::MapperTnnV() :
    vd_p_(CFG.capacity().n, 0),
    vd_m_(CFG.capacity().n, 0),
    tmp_out_(CFG.capacity().m, 0.0),
    tmp_out_lsb_(CFG.capacity().m, 0.0),
    tmp_out_msb_(CFG.capacity().m, 0.0),
    tmp_out_fp_(CFG.capacity().m, 0.0),
    Mapper(PROPERTIES) {}

MapperTnnV::~MapperTnnV() {}

void MapperTnnV::d_write(const int32_t *mat, int32_t m_matrix,
                         int32_t n_matrix) {
    d_write_tc_tnn(mat, m_matrix, n_matrix, true);

    if (CFG.mvm_profile) {
        // Construct new MVM profile stratum
        std::optional<std::reference_wrapper<std::vector<std::vector<int32_t>>>>
            gd_m{std::ref(gd_m_)};
        float avg_cell_val =
            get_average_cell_value(gd_p_, gd_m, m_matrix, n_matrix, 0, 1);
        mvm_prof_cur_strat_ =
            mvm_prof_strat_factory_->get_stratum(std::map<std::string, float>{
                {"rows", n_matrix * PROPERTIES.row_mult},
                {"cols", m_matrix * PROPERTIES.col_mult},
                {"avg_cell_val", avg_cell_val}});
    }
}

void MapperTnnV::a_write(int32_t m_matrix, int32_t n_matrix) {
    a_write_p_m_bnn_tnn(m_matrix, n_matrix);

    // Set conductance matrix of parasitic solver
    if (CFG.parasitics) {
        par_solver_->set_conductance_matrix(ia_p_, ia_m_, CFG.state_columns(),
                                            CFG.capacity().n);
    }
}

void MapperTnnV::d_mvm(int32_t *res, const int32_t *vec, const int32_t *mat,
                       int32_t m_matrix, int32_t n_matrix) {
    const std::vector<uint32_t> &split = CFG.SPLIT;

    if (split != std::vector<uint32_t>{1, 1}) {
        std::cerr << "Not implemented: SPLIT must be {1, 1} for TNN_V."
                  << std::endl;
        std::exit(EXIT_FAILURE);
    }

    // Calculate sum over all inputs
    int64_t inp_sum = 0;
    for (size_t n = 0; n < n_matrix; ++n) {
        inp_sum += vec[n];
    }

    for (size_t n = 0; n < n_matrix; ++n) {
        if (vec[n] == +1) {
            vd_p_[n] = 1;
            vd_m_[n] = 0;
        } else if (vec[n] == -1) {
            vd_m_[n] = 1;
            vd_p_[n] = 0;
        } else if (vec[n] == 0) {
            vd_m_[n] = 0;
            vd_p_[n] = 0;
        } else {
            std::cerr << "TNN input is neither 0 nor +1 nor -1.";
            abort();
        }
    }

    for (size_t m = 0; m < m_matrix; ++m) {
        for (size_t n = 0; n < n_matrix; ++n) {
            res[m] += gd_p_[m][n] * (vd_p_[n] - vd_m_[n]) +
                      (gd_m_[m][n] * (vd_p_[n] - vd_m_[n]) << 1);
        }
        res[m] -= inp_sum;
    }
}

void MapperTnnV::a_mvm(int32_t *res, const int32_t *vec, const int32_t *mat,
                       int32_t m_matrix, int32_t n_matrix, const char *l_name) {
    const std::vector<uint32_t> &split = CFG.SPLIT;
    std::fill(tmp_out_fp_.begin(), tmp_out_fp_.end(), 0.0);

    if (split != std::vector<uint32_t>{1, 1}) {
        std::cerr << "Not implemented: SPLIT must be {1, 1} for TNN_V."
                  << std::endl;
        std::exit(EXIT_FAILURE);
    }

    // Calculate sum over all inputs
    int64_t inp_sum = 0;
    for (size_t n = 0; n < n_matrix; ++n) {
        inp_sum += vec[n];
    }

    for (size_t n = 0; n < n_matrix; ++n) {
        if (vec[n] == +1) {
            vd_p_[n] = 1;
            vd_m_[n] = 0;
        } else if (vec[n] == -1) {
            vd_m_[n] = 1;
            vd_p_[n] = 0;
        } else if (vec[n] == 0) {
            vd_m_[n] = 0;
            vd_p_[n] = 0;
        } else {
            std::cerr << "TNN input is neither 0 nor +1 nor -1.";
            abort();
        }
    }

    // Remove the HRS current of each active input before the ADC
    int32_t n_inp_p = 0;
    int32_t n_inp_m = 0;
    for (size_t n = 0; n < n_matrix; ++n) {
        n_inp_p += vd_p_[n];
        n_inp_m += vd_m_[n];
    }
    const float hrs_offset_p = -n_inp_p * CFG.HRS;
    const float hrs_offset_m = -n_inp_m * CFG.HRS;

    if (!CFG.parasitics) {
        // LSB weights ia_p_ ; positive input
        std::fill(tmp_out_.begin(), tmp_out_.end(), 0.0);
        for (size_t m = 0; m < m_matrix; ++m) {
            for (size_t n = 0; n < n_matrix; ++n) {
                tmp_out_[m] += ia_p_[m][n] * vd_p_[n];
            }
        }
        adc_->convert(tmp_out_, tmp_out_, m_matrix, 1 / i_mm_, hrs_offset_p,
                      l_name);
        for (size_t m = 0; m < m_matrix; ++m) {
            tmp_out_fp_[m] += tmp_out_[m];
        }

        // LSB weights ia_p_ ; negative input
        std::fill(tmp_out_.begin(), tmp_out_.end(), 0.0);
        for (size_t m = 0; m < m_matrix; ++m) {
            for (size_t n = 0; n < n_matrix; ++n) {
                tmp_out_[m] += ia_p_[m][n] * vd_m_[n];
            }
        }
        adc_->convert(tmp_out_, tmp_out_, m_matrix, 1 / i_mm_, hrs_offset_m,
                      l_name);
        for (size_t m = 0; m < m_matrix; ++m) {
            tmp_out_fp_[m] -= tmp_out_[m];
        }

        // MSB weights ia_m_ ; positive input
        std::fill(tmp_out_.begin(), tmp_out_.end(), 0.0);
        for (size_t m = 0; m < m_matrix; ++m) {
            for (size_t n = 0; n < n_matrix; ++n) {
                tmp_out_[m] += ia_m_[m][n] * vd_p_[n];
            }
        }
        adc_->convert(tmp_out_, tmp_out_, m_matrix, 2 / i_mm_, hrs_offset_p,
                      l_name);
        for (size_t m = 0; m < m_matrix; ++m) {
            tmp_out_fp_[m] += tmp_out_[m];
        }

        // MSB weights ia_m_ ; negative input
        std::fill(tmp_out_.begin(), tmp_out_.end(), 0.0);
        for (size_t m = 0; m < m_matrix; ++m) {
            for (size_t n = 0; n < n_matrix; ++n) {
                tmp_out_[m] += ia_m_[m][n] * vd_m_[n];
            }
        }
        adc_->convert(tmp_out_, tmp_out_, m_matrix, 2 / i_mm_, hrs_offset_m,
                      l_name);
        for (size_t m = 0; m < m_matrix; ++m) {
            tmp_out_fp_[m] -= tmp_out_[m];
        }
    } else {
        // Positive input
        par_solver_->compute_currents(vd_p_, tmp_out_, 2 * m_matrix, n_matrix);
        for (size_t m = 0; m < m_matrix; m++) {
            tmp_out_lsb_[m] = tmp_out_[2 * m];
            tmp_out_msb_[m] = tmp_out_[2 * m + 1];
        }
        adc_->convert(tmp_out_lsb_, tmp_out_lsb_, m_matrix, 1 / i_mm_,
                      hrs_offset_p, l_name);
        adc_->convert(tmp_out_msb_, tmp_out_msb_, m_matrix, 2 / i_mm_,
                      hrs_offset_p, l_name);
        for (size_t m = 0; m < m_matrix; m++) {
            tmp_out_fp_[m] += tmp_out_lsb_[m];
            tmp_out_fp_[m] += tmp_out_msb_[m];
        }

        // Negative input
        par_solver_->compute_currents(vd_m_, tmp_out_, 2 * m_matrix, n_matrix);
        for (size_t m = 0; m < m_matrix; m++) {
            tmp_out_lsb_[m] = tmp_out_[2 * m];
            tmp_out_msb_[m] = tmp_out_[2 * m + 1];
        }
        adc_->convert(tmp_out_lsb_, tmp_out_lsb_, m_matrix, 1 / i_mm_,
                      hrs_offset_m, l_name);
        adc_->convert(tmp_out_msb_, tmp_out_msb_, m_matrix, 2 / i_mm_,
                      hrs_offset_m, l_name);
        for (size_t m = 0; m < m_matrix; m++) {
            tmp_out_fp_[m] -= tmp_out_lsb_[m];
            tmp_out_fp_[m] -= tmp_out_msb_[m];
        }
    }

    for (size_t m = 0; m < m_matrix; ++m) {
        res[m] += tmp_out_fp_[m];
        res[m] -= inp_sum;
    }

    if (CFG.mvm_profile) {
        // Profile inputs vd_p and vd_m as separate MVMs
        float avg_input_val_p =
            get_average_input_value(vd_p_, std::nullopt, n_matrix);
        float avg_input_val_m =
            get_average_input_value(vd_m_, std::nullopt, n_matrix);
        profile_mvm(avg_input_val_p, l_name);
        profile_mvm(avg_input_val_m, l_name);
    }
}

} // namespace nq
